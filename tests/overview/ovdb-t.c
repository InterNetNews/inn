/*  Test suite for ovdb search locking.
**
**  ovdb_search must not keep a Berkeley DB page lock between calls.  On the
**  old code the search cursor stays open (holding a read lock on the
**  overview leaf page) between ovdb_search calls, so a concurrent writer on
**  that page -- here ovdb_add of one more article in the same group -- blocks
**  on the read lock.  The writer uses a different, transactional locker, and
**  the reader's cursor is not itself waiting, so there is no lock cycle and
**  the deadlock detector never breaks it: the writer waits indefinitely.
**
**  The test opens a search, fetches one record (leaving the search open),
**  then adds another article under an alarm.  On the base revision the add
**  blocks and the alarm handler reports the failure.  With the fix the
**  cursor is already closed, the add returns, and the rest of the
**  range still comes back complete and in order.  Four more checks read a
**  group of more than two batches: once with all fields, comparing each
**  record's data, token and arrival time; once cycling through the fields
**  asked for, so that the batch is read again whenever a call asks for
**  more; once removing the group after the first record, after which the
**  search returns the rest of its current batch and ends; and once removing
**  the group after the first record and adding it again with records of its
**  own, after which the search finds the group at a new ID and goes on with
**  the new group's records.  A compacting expireover moves a group to a new
**  ID through the same search code; this test does not run expireover.
**
**  Not covered: an old ID that another group gets while a search is open,
**  and the warning after three reads of a batch in a row each find the
**  group at a new ID.  They need a hundred or more IDs freed during a
**  search, or the group moved to a new ID before each of three lookups for
**  one batch, which this test does not do.
**
**  Berkeley DB only; skips when INN was built without it.  Also check
**  commit failures, read-server clients, fallback and shared memory use.
*/

#define LIBTEST_NEW_FORMAT 1

#include "portable/system.h"

#ifdef HAVE_UNIX_DOMAIN_SOCKETS
#    include "portable/socket-unix.h"
#    include "portable/socket.h"
#    if HAVE_GETRLIMIT && HAVE_SETRLIMIT
#        include <sys/resource.h>
#    endif
#    ifdef HAVE_SYS_SELECT_H
#        include <sys/select.h>
#    endif
#    include <sys/wait.h>
#endif
#include <errno.h>
#include <fcntl.h>
#include <pwd.h>
#include <signal.h>
#include <sys/ipc.h>
#include <sys/shm.h>
#include <sys/stat.h>
#include <time.h>

#include "inn/innconf.h"
#include "inn/libinn.h"
#include "inn/messages.h"
#include "inn/ov.h"
#include "inn/storage.h"
#include "tap/basic.h"
#include "tap/messages.h"

#include "../storage/ovdb/ovdb-private.h"
#include "../storage/ovdb/ovdb.h"

#ifdef HAVE_BDB

static const TOKEN faketoken = {1, 1, ""};
static const char ovgroup[] = "test.ovdb";
#    define NARTS 10

/* A second group with more records than one batch of ovdb_search holds, to
   check that a search returns each record once, in order, across batches.
   A batch holds BATCH records (SEARCH_BATCH in storage/ovdb/ovdb.c), as
   these records are far smaller than its byte limit. */
static const char manygroup[] = "test.ovdb.many";
#    define NMANY           150
#    define BATCH           64

/* Each article arrives at a time of its own, to check what a search
   returns for it. */
#    define ARRIVED(artnum) ((time_t) 1700000000 + (time_t) (artnum))

/* A group removed while a search is open and added again with records of
   its own, which arrive at other times than the first ones. */
static const char againgroup[] = "test.ovdb.again";
#    define REARRIVED(artnum) ((time_t) 1800000000 + (time_t) (artnum))

/* The writer blocks inside Berkeley DB on the base revision and never returns,
   so the alarm handler, not the normal path, reports test 3 and exits.  Keep
   it async-signal-safe: a fixed write() and _exit(). */
__attribute__((__noreturn__)) static void
alarm_handler(int sig UNUSED)
{
    static const char msg[] =
        "not ok 3 - ovdb_add returns while a search is open\n"
        "# ovdb_add blocked on the open search's page read lock\n";
    if (write(STDOUT_FILENO, msg, sizeof(msg) - 1) < 0)
        _exit(2);
    _exit(1);
}

static void
fake_innconf(void)
{
    struct passwd *pw;

    innconf = xcalloc(1, sizeof(*innconf));
    innconf->enableoverview = true;
    innconf->groupbaseexpiry = true;
    innconf->keepmmappedthreshold = 1024;
    innconf->nfsreader = false;
    innconf->overcachesize = 20;
    innconf->ovflushcount = 50;
    innconf->ovgrouppat = NULL;
    innconf->ovmethod = xstrdup("ovdb");
    innconf->pathdb = xstrdup("ov-tmp");
    innconf->pathetc = xstrdup("ov-tmp");
    innconf->pathoverview = xstrdup("ov-tmp");
    innconf->pathrun = xstrdup("ov-tmp");
    /* ovdb refuses to open unless it is running as runasuser, which it looks
       up by name; use the current user (as api-t.c's ovdb tests do). */
    pw = getpwuid(geteuid());
    if (pw == NULL)
        skip_all("cannot find the name of the current user");
    innconf->runasuser = xstrdup(pw->pw_name);
}

/* A begin failure must report the error returned by Berkeley DB. */
static int
fail_begin(DB_ENV *env UNUSED, DB_TXN *parent UNUSED, DB_TXN **txn UNUSED,
           uint32_t flags UNUSED)
{
    return EIO;
}

/* A minimal but realistically shaped overview record (field values only; the
   article number is the key, passed to ovdb_add separately). */
static char *
make_overview(int artnum, int *len)
{
    char *data;

    xasprintf(&data,
              "article %d\ttester <t@example.com>\t"
              "Thu, 01 Jan 2026 00:00:00 +0000\t<%d@test.ovdb>\t\t100\t5\t"
              "Xref: test.example.com %s:%d",
              artnum, artnum, ovgroup, artnum);
    *len = (int) strlen(data);
    return data;
}

/* A failed commit ends the transaction.  Abort a real transaction so the
   writes succeed but no record is committed. */
static int (*real_txn_begin)(DB_ENV *, DB_TXN *, DB_TXN **, uint32_t);
static bool commit_attempted;

static int
fail_commit(DB_TXN *txn, uint32_t flags UNUSED)
{
    commit_attempted = true;
    if (txn->abort(txn) != 0)
        bail("cannot abort test transaction");
    return EIO;
}

static int
begin_with_failed_commit(DB_ENV *env, DB_TXN *parent, DB_TXN **txn,
                         uint32_t flags)
{
    int status;

    status = real_txn_begin(env, parent, txn, flags);
    if (status == 0)
        (*txn)->commit = fail_commit;
    return status;
}

/* Whether the overview data of artnum, as returned by a search, is what the
   test stored for it. */
static bool
same_data(int artnum, const char *line, int len)
{
    char *want;
    int wantlen;
    bool same;

    want = make_overview(artnum, &wantlen);
    same = line != NULL && len == wantlen && memcmp(line, want, len) == 0;
    free(want);
    return same;
}

/* Whether the token and arrival time of artnum, as returned by a search, are
   what the test stored for it. */
static bool
same_meta(ARTNUM artnum, const TOKEN *token, time_t arrived)
{
    return memcmp(token, &faketoken, sizeof(TOKEN)) == 0
           && arrived == ARRIVED(artnum);
}

/* Group changes have to report a commit failure even when all the
   individual writes succeeded. */
static void
check_group_changes(void)
{
    char group[] = "test.ovdb.group";
    DB_TXN_STAT *stats;
    bool result;
    int flag;

    real_txn_begin = OVDBenv->txn_begin;
    errors_capture();
    commit_attempted = false;
    OVDBenv->txn_begin = begin_with_failed_commit;
    result = OVgroupadd(group, 1, 0, (char *) "y");
    OVDBenv->txn_begin = real_txn_begin;
    ok(commit_attempted && !result && errors != NULL
           && !OVgroupstats(group, NULL, NULL, NULL, NULL),
       "a failed group creation leaves the group absent");

    if (!OVgroupadd(group, 1, 0, (char *) "y"))
        bail("cannot create group on retry");
    errors_capture();
    commit_attempted = false;
    OVDBenv->txn_begin = begin_with_failed_commit;
    result = OVgroupadd(group, 0, 0, (char *) "m");
    OVDBenv->txn_begin = real_txn_begin;
    ok(commit_attempted && !result && errors != NULL
           && OVgroupstats(group, NULL, NULL, NULL, &flag) && flag == 'y',
       "a failed group update keeps the old flag");

    errors_capture();
    commit_attempted = false;
    OVDBenv->txn_begin = begin_with_failed_commit;
    result = OVgroupdel(group);
    OVDBenv->txn_begin = real_txn_begin;
    errors_uncapture();
    ok(commit_attempted && !result && errors != NULL
           && OVgroupstats(group, NULL, NULL, NULL, NULL),
       "a failed group deletion keeps the group visible");
    free(errors);
    errors = NULL;

    if (!OVgroupdel(group))
        bail("cannot delete group on retry");
    ok(OVgroupdel(group), "deleting a group twice succeeds");
    if (OVDBenv->txn_stat(OVDBenv, &stats, 0) != 0) {
        skip("Berkeley DB transaction statistics unavailable");
    } else {
        is_int(0, stats->st_nactive,
               "no transaction left after repeated deletion");
        free(stats);
    }
}

#    ifdef HAVE_UNIX_DOMAIN_SOCKETS
static bool
read_exact(int fd, void *buffer, size_t length)
{
    size_t used = 0;
    ssize_t count;

    while (used < length) {
        count = read(fd, (char *) buffer + used, length - used);
        if (count <= 0)
            return false;
        used += count;
    }
    return true;
}

static bool
serve_groupstats(int fd)
{
    struct rs_cmd command;
    struct rs_groupstats reply = {0};
    char group[sizeof(ovgroup)];

    if (!read_exact(fd, &command, sizeof(command))
        || command.what != CMD_GROUPSTATS || command.grouplen != sizeof(group)
        || !read_exact(fd, group, sizeof(group))
        || memcmp(group, ovgroup, sizeof(group)) != 0)
        return false;

    reply.status = CMD_GROUPSTATS;
    reply.count = 1;
    return xwrite(fd, &reply, sizeof(reply)) == (ssize_t) sizeof(reply);
}

/* Rejected names send no request and leave the connection usable. */
static void
check_long_group_client(const char *program)
{
    struct sockaddr_un sa;
    struct rs_cmd command;
    int fd, client, status;
    pid_t pid;
    bool served;
    void (*old_sigpipe)(int);

    signal(SIGALRM, SIG_DFL);
    old_sigpipe = signal(SIGPIPE, SIG_IGN);
    alarm(10);
    fd = socket(AF_UNIX, SOCK_STREAM, 0);
    memset(&sa, 0, sizeof(sa));
    sa.sun_family = AF_UNIX;
    strlcpy(sa.sun_path, "ov-tmp/ovdb.server", sizeof(sa.sun_path));
    if (fd < 0 || bind(fd, (struct sockaddr *) &sa, SUN_LEN(&sa)) < 0
        || listen(fd, 1) < 0)
        sysbail("cannot listen for ovdb client test");
    pid = fork();
    if (pid < 0)
        sysbail("fork");
    if (pid == 0) {
        close(fd);
        execlp(program, program, "--long-group-client", (char *) NULL);
        _exit(1);
    }
    client = accept(fd, NULL, NULL);
    if (client < 0)
        sysbail("cannot accept ovdb client test");
    served = xwrite(client, OVDB_SERVER_BANNER, sizeof(OVDB_SERVER_BANNER))
                 == (ssize_t) sizeof(OVDB_SERVER_BANNER)
             && serve_groupstats(client) && serve_groupstats(client)
             && read_exact(client, &command, sizeof(command))
             && command.what == CMD_QUIT;
    close(client);
    close(fd);
    if (waitpid(pid, &status, 0) < 0)
        sysbail("waitpid");
    ok(served && WIFEXITED(status) && WEXITSTATUS(status) == 0,
       "read-server client handles oversized names and reopens directly");
    if (unlink(sa.sun_path) < 0)
        sysbail("cannot remove ovdb client test socket");
    alarm(0);
    signal(SIGPIPE, old_sigpipe);
}

/* A full read server accepts the connection and closes it without a
   banner.  Verify the reader can still query the database directly. */
static bool fallback;

static void
record_notice(size_t len UNUSED, const char *format, va_list args UNUSED,
              int error UNUSED)
{
    if (strstr(format, "direct database access") != NULL)
        fallback = true;
}

static void
check_fallback(const char *program)
{
    struct sockaddr_un sa;
    int fd, status, client;
    pid_t pid;

    signal(SIGALRM, SIG_DFL);
    alarm(10);
    fd = socket(AF_UNIX, SOCK_STREAM, 0);
    memset(&sa, 0, sizeof(sa));
    sa.sun_family = AF_UNIX;
    strlcpy(sa.sun_path, "ov-tmp/ovdb.server", sizeof(sa.sun_path));
    if (fd < 0 || bind(fd, (struct sockaddr *) &sa, SUN_LEN(&sa)) < 0
        || listen(fd, 1) < 0)
        sysbail("cannot listen for ovdb reader");
    pid = fork();
    if (pid < 0)
        sysbail("fork");
    if (pid == 0) {
        close(fd);
        execlp(program, program, "--reader", (char *) NULL);
        _exit(1);
    }
    client = accept(fd, NULL, NULL);
    if (client < 0)
        sysbail("cannot accept reader");
    close(client);
    close(fd);
    ok(waitpid(pid, &status, 0) == pid && WIFEXITED(status)
           && WEXITSTATUS(status) == 0,
       "EOF before the banner falls back to direct database access");
    alarm(0);
}

/* A reader socket at FD_SETSIZE cannot be passed to select. */
static bool high_fd_warned;

static void
record_warning(size_t len UNUSED, const char *format, va_list args UNUSED,
               int error UNUSED)
{
    if (strstr(format, "too high for select") != NULL)
        high_fd_warned = true;
}

/* Leave room for Berkeley DB to open its files above FD_SETSIZE.
   Only change the soft limit in this child. */
static int
high_fd_reader(void)
{
    int count, fd;
    bool found;
#        if HAVE_GETRLIMIT && HAVE_SETRLIMIT && defined(RLIMIT_NOFILE)
    const rlim_t needed = (rlim_t) FD_SETSIZE + 64;
    struct rlimit limit;

    if (getrlimit(RLIMIT_NOFILE, &limit) < 0)
        return 1;
    if (limit.rlim_cur != RLIM_INFINITY && limit.rlim_cur < needed) {
        if (limit.rlim_max != RLIM_INFINITY && limit.rlim_max < needed)
            return 77;
        limit.rlim_cur = needed;
        if (setrlimit(RLIMIT_NOFILE, &limit) < 0)
            return 77;
    }
#        else
    if (getfdlimit() < FD_SETSIZE + 64)
        return 77;
#        endif

    /* Make FD_SETSIZE the first free descriptor. */
    do
        fd = dup(STDOUT_FILENO);
    while (fd >= 0 && fd < FD_SETSIZE);
    if (fd != FD_SETSIZE || close(fd) < 0)
        return 1;

    message_handlers_warn(1, record_warning);
    if (!OVopen(OV_READ))
        return 1;
    found = OVgroupstats((char *) ovgroup, NULL, NULL, &count, NULL);
    OVclose();
    if (fcntl(fd, F_GETFD) != -1 || errno != EBADF)
        return 1;
    return (high_fd_warned && found && count == NARTS + 1) ? 0 : 1;
}

/* Run without a listener.  A failed connect also falls back to direct
   access, so require the specific warning from the descriptor check. */
static void
check_high_fd(const char *program)
{
    int status;
    pid_t pid;

    signal(SIGALRM, SIG_DFL);
    alarm(20);
    pid = fork();
    if (pid < 0)
        sysbail("fork");
    if (pid == 0) {
        execlp(program, program, "--high-fd-reader", (char *) NULL);
        _exit(1);
    }
    if (waitpid(pid, &status, 0) != pid)
        sysbail("waitpid");
    alarm(0);
    if (WIFEXITED(status) && WEXITSTATUS(status) == 77)
        skip("cannot raise the descriptor limit above FD_SETSIZE");
    else
        ok(WIFEXITED(status) && WEXITSTATUS(status) == 0,
           "reader closes socket at FD_SETSIZE and reads database directly");
}
#    endif

/* Fail the commit of one particular transaction during expiration. */
static unsigned int fail_at;

static int
begin_expire(DB_ENV *env, DB_TXN *parent, DB_TXN **txn, uint32_t flags)
{
    if (fail_at > 0 && --fail_at == 0)
        return begin_with_failed_commit(env, parent, txn, flags);
    return real_txn_begin(env, parent, txn, flags);
}

/* Start the group transaction, then fail to start the first batch. */
static int
begin_before_failure(DB_ENV *env, DB_TXN *parent, DB_TXN **txn, uint32_t flags)
{
    env->txn_begin = fail_begin;
    return real_txn_begin(env, parent, txn, flags);
}

static void
check_skipped_purge(const char *reason)
{
    bool result;

    errors_capture();
    result = OVexpiregroup(NULL, NULL, NULL, NULL);
    errors_uncapture();
    ok(!result && errors != NULL && strstr(errors, "skipping purge") != NULL
           && strstr(errors, "expiration failed") != NULL,
       "explain why the purge was skipped after %s", reason);
    free(errors);
    errors = NULL;
}

/* A group whose timestamp predates the run looks forgotten if expiration
   fails before updating it.  Check the record as well as the return code. */
static void
check_purge(TOKEN token, char *data, int len)
{
    char group[] = "test.old";
    char missing[] = "test.missing";
    TOKEN found;
    bool result;
    int low = -1;

    if (!OVgroupadd(group, 1, 0, (char *) "y")
        || ovdb_add(group, 1, token, data, len, ARRIVED(1), 0)
               != OVADDCOMPLETED)
        bail("cannot populate %s", group);

    /* Timestamps have one-second resolution.  A missing group runs the
       initial cleanup without updating the timestamp of our test group. */
    sleep(1);
    if (OVexpiregroup(missing, NULL, NULL, NULL))
        bail("unexpectedly found %s", missing);
    real_txn_begin = OVDBenv->txn_begin;
    errors_capture();
    OVDBenv->txn_begin = begin_before_failure;
    result = OVexpiregroup(group, &low, NULL, NULL);
    OVDBenv->txn_begin = real_txn_begin;
    errors_uncapture();
    ok(!result && low == -1 && errors != NULL
           && strstr(errors, "txn_begin") != NULL,
       "expiration reports a failure to start the batch");

    /* Neither a successful group nor a missing group clears the error. */
    if (!OVgroupadd((char *) "test.empty", 1, 0, (char *) "y")
        || !OVexpiregroup((char *) "test.empty", NULL, NULL, NULL)
        || OVexpiregroup(missing, NULL, NULL, NULL))
        bail("unexpected result expiring subsequent groups");
    check_skipped_purge("a batch fails to start");
    ok(OVgroupstats(group, NULL, NULL, NULL, NULL)
           && OVgetartinfo(group, 1, &found)
           && memcmp(&found, &token, sizeof(token)) == 0,
       "the old group and its overview record survive the purge");

    /* In the next run omit the old group.  A missing group alone must
       not keep the purge from removing a genuinely forgotten group. */
    OVclose();
    if (!OVopen(OV_READ | OV_WRITE))
        bail("cannot reopen ovdb");
    ok(!OVexpiregroup(missing, NULL, NULL, NULL)
           && OVexpiregroup(NULL, NULL, NULL, NULL)
           && !OVgroupstats(group, NULL, NULL, NULL, NULL),
       "a missing group does not block the next purge");
}

static void
check_expiration(void)
{
    static char groups[][16] = {"test.start", "test.compact", "test.recount"};
    char article[] = "Message-ID: <1@test.ovdb>\r\n\r\nSample\r\n.\r\n";
    struct iovec iov = {article, sizeof(article) - 1};
    ARTHANDLE handle = ARTHANDLE_INITIALIZER;
    TOKEN token, found;
    bool value = true, result;
    char *data;
    int low, len;
    unsigned int i;
    FILE *conf;

    /* Keep a real article in the spool.  Each group should retain its
       overview record when expiration checks that the article exists. */
    innconf->groupbaseexpiry = false;
    innconf->patharticles = xstrdup("ov-tmp");
    conf = fopen("ov-tmp/storage.conf", "w");
    if (conf == NULL
        || fputs("method timehash {\n newsgroups: *\n class: 0\n}\n", conf)
               == EOF
        || fclose(conf) != 0)
        sysbail("cannot write storage.conf");
    if (!SMsetup(SM_RDWR, &value) || !SMinit())
        bail("cannot initialize storage");
    handle.type = TOKEN_EMPTY;
    handle.data = article;
    handle.len = iov.iov_len;
    handle.iov = &iov;
    handle.iovcnt = 1;
    handle.groups = (char *) "test.compact:1";
    handle.groupslen = strlen(handle.groups);
    token = SMstore(handle);
    if (token.type == TOKEN_EMPTY)
        bail("cannot store article: %s", SMerrorstr);

    if (!OVopen(OV_READ | OV_WRITE))
        bail("cannot reopen ovdb");
    data = make_overview(1, &len);
    check_purge(token, data, len);
    real_txn_begin = OVDBenv->txn_begin;
    for (i = 0; i < ARRAY_SIZE(groups); i++) {
        /* A one-record group needs the initial transaction and one
           batch.  Adding the same number twice forces a recount in a
           third transaction. */
        if (!OVgroupadd(groups[i], 1, 0, (char *) "y")
            || ovdb_add(groups[i], 1, token, data, len, ARRIVED(1), 0)
                   != OVADDCOMPLETED)
            bail("cannot populate %s", groups[i]);
        if (i == 2
            && ovdb_add(groups[i], 1, token, data, len, ARRIVED(1), 0)
                   != OVADDCOMPLETED)
            bail("cannot replace overview record");
        ovdb_conf.nocompact = (i == 1) ? 0 : 1;
        low = -1;
        fail_at = i + 1;
        commit_attempted = false;
        errors_capture();
        OVDBenv->txn_begin = begin_expire;
        result = OVexpiregroup(groups[i], &low, NULL, NULL);
        OVDBenv->txn_begin = real_txn_begin;
        errors_uncapture();
        ok(commit_attempted && !result && low == -1 && errors != NULL,
           "%s reports a failed commit without publishing a low mark",
           groups[i]);
    }
    free(data);
    check_skipped_purge("a failed commit");
    OVclose();

    if (!OVopen(OV_READ | OV_WRITE))
        bail("cannot reopen ovdb");
    ok(OVgetartinfo(groups[1], 1, &found)
           && memcmp(&found, &token, sizeof(token)) == 0,
       "failed compaction preserves the original record after reopen");
    ok(OVexpiregroup(NULL, NULL, NULL, NULL),
       "reopening ovdb allows the next purge");
    OVclose();
    SMshutdown();
}

/* Use a separate environment so the other tests still cover mmap. */
static void
check_shm_permissions(void)
{
    static char home[] = "ov-tmp/shm";
    const int nkeys = 16;
    const unsigned int expected = (NEWSUMASK == 022) ? 0640 : 0660;
    struct shmid_ds info;
    key_t key;
    int id, i, status, saved_errno;
    bool found = false, valid = true;

    if (mkdir(home, 0700) < 0)
        sysbail("cannot create %s", home);
    key = ftok(home, 'O');
    if (key == (key_t) -1)
        sysbail("cannot get an IPC key for %s", home);

    /* Leave room for the cache and the other Berkeley DB regions.  The
       number of consecutive keys depends on the Berkeley DB version. */
    if (key <= 0 || key > INT_MAX - nkeys) {
        skip("no usable shared memory key");
        return;
    }
    for (i = 0; i < nkeys; i++) {
        if (shmget(key + i, 1, 0) >= 0 || errno != ENOENT) {
            skip("shared memory keys unavailable");
            return;
        }
    }

    /* The earlier tests have already read and cached ovdb.conf. */
    ovdb_conf.home = home;
    ovdb_conf.useshm = 1;
    ovdb_conf.shmkey = (int) key;
    /* Keep the regions small for systems with low shared memory limits. */
    ovdb_conf.cachesize = 512 * 1024;
    ovdb_conf.maxlocks = 128;
    errno = 0;
    status = ovdb_open_berkeleydb(OV_WRITE, 0);
    saved_errno = errno;
    ovdb_close_berkeleydb();

    /* After a partial open, DB_ENV->remove can succeed without removing
       any regions.  Check every key and remove only regions we created. */
    for (i = 0; i < nkeys; i++) {
        id = shmget(key + i, 1, 0);
        if (id < 0 && errno == ENOENT)
            continue;
        if (id < 0 || shmctl(id, IPC_STAT, &info) < 0
            || info.shm_cpid != getpid() || info.shm_perm.cuid != geteuid()) {
            diag("cannot verify the creator of ovdb region %d", i);
            valid = false;
            continue;
        }
        found = true;
        if ((info.shm_perm.mode & 0777) != expected) {
            diag("ovdb region %d has mode %04o", i,
                 (unsigned int) info.shm_perm.mode & 0777);
            valid = false;
        }
        if (shmctl(id, IPC_RMID, NULL) < 0) {
            sysdiag("cannot remove ovdb region %d", i);
            valid = false;
        }
    }

    /* Berkeley DB may report DB_RUNRECOVERY after running out of shared
       memory partway through an open. */
    if (status == DB_RUNRECOVERY && found
        && (saved_errno == ENOMEM || saved_errno == ENOSPC))
        status = saved_errno;
    if (status == 0 || !valid)
        ok(found && valid, "ovdb creates shared memory regions with mode %04o",
           expected);
    else if (status == ENOSYS || status == ENOMEM || status == ENOSPC
             || status == EACCES || status == EPERM)
        skip("cannot allocate System V shared memory: %s",
             db_strerror(status));
    else
        ok(false, "cannot open shared memory environment: %s",
           db_strerror(status));
}

int
main(int argc UNUSED, char **argv UNUSED)
{
    void *search;
    ARTNUM artnum;
    char *data, *line;
    int len, i, prev;
    time_t arrived;
    TOKEN token;
    OVADDRESULT added;
    bool ordered;
    FILE *conf;

    fake_innconf();
#    ifdef HAVE_UNIX_DOMAIN_SOCKETS
    if (argc == 2 && strcmp(argv[1], "--long-group-client") == 0) {
        char longgroup[OVDB_SERVER_MAX_GROUPLEN + 1];
        int count;

        alarm(10);
        memset(longgroup, 'x', sizeof(longgroup) - 1);
        longgroup[sizeof(longgroup) - 1] = '\0';
        if (!OVopen(OV_READ))
            return 1;
        if (!OVgroupstats((char *) ovgroup, NULL, NULL, &count, NULL)
            || count != 1 || OVgroupstats(longgroup, NULL, NULL, NULL, NULL)
            || ovdb_opensearch(longgroup, 1, 1) != NULL
            || ovdb_getartinfo(longgroup, 1, NULL)
            || !OVgroupstats((char *) ovgroup, NULL, NULL, &count, NULL)
            || count != 1)
            return 1;
        OVclose();

        /* Closing a read-server client must allow a direct open. */
        if (!OVopen(OV_READ | OV_WRITE))
            return 1;
        if (!OVgroupstats((char *) ovgroup, NULL, NULL, &count, NULL)
            || count != NARTS + 1)
            return 1;
        OVclose();
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "--high-fd-reader") == 0) {
        alarm(10);
        return high_fd_reader();
    }
    if (argc == 2 && strcmp(argv[1], "--reader") == 0) {
        int count;
        bool found;

        alarm(10);
        message_handlers_notice(1, record_notice);
        if (!OVopen(OV_READ))
            return 1;
        found = OVgroupstats((char *) ovgroup, NULL, NULL, &count, NULL);
        OVclose();
        return (fallback && found && count > 0) ? 0 : 1;
    }
#    endif

    /* Fresh ovdb environment under ov-tmp/.  Readers use ovdb_server; the
       writer opens the database directly. */
    if (system("/bin/rm -rf ov-tmp && mkdir ov-tmp") != 0)
        bail("cannot create ov-tmp");
    conf = fopen("ov-tmp/ovdb.conf", "w");
    if (conf == NULL)
        sysbail("cannot write ov-tmp/ovdb.conf");
    fputs("readserver true\n", conf);
    fclose(conf);

    /* ovdb_open (OVDB_LOCK_NORMAL) refuses to open unless the lock file and a
       running ovdb_monitor are present -- normally created by ovdb_init and
       ovdb_monitor.  Bootstrap them in pathrun: an empty lock file and a
       monitor pidfile pointing at this process (so the liveness check passes).
       No real monitor is needed here: the scenario has no lock cycle, so the
       deadlock detector would do nothing. */
    {
        int fd = open("ov-tmp/ovdb.sem", O_CREAT | O_RDWR, 0660);
        if (fd < 0)
            sysbail("cannot create ov-tmp/ovdb.sem");
        close(fd);
        conf = fopen("ov-tmp/ovdb_monitor.pid", "w");
        if (conf == NULL)
            sysbail("cannot write ov-tmp/ovdb_monitor.pid");
        fprintf(conf, "%ld\n", (long) getpid());
        fclose(conf);
    }

    if (!OVopen(OV_READ | OV_WRITE))
        bail("OVopen failed");

    plan(29);

    if (!OVgroupadd((char *) ovgroup, 1, 0, (char *) "y"))
        bail("OVgroupadd failed");
    for (i = 1; i <= NARTS; i++) {
        data = make_overview(i, &len);
        if (ovdb_add(ovgroup, i, faketoken, data, len, ARRIVED(i), 0)
            != OVADDCOMPLETED)
            bail("ovdb_add %d failed", i);
        free(data);
    }
    ok(true, "%d articles added", NARTS);

    /* Reader: open a search over the whole range and fetch one record,
       leaving the search open (on the base this holds a page read lock). */
    search = OVopensearch((char *) ovgroup, 1, NARTS);
    if (search == NULL)
        bail("OVopensearch failed");
    if (!OVsearch(search, &artnum, &line, &len, &token, &arrived))
        bail("first OVsearch returned nothing");
    ok(artnum == 1, "search returns the first record");

    /* Writer: add one more article while the search is open.  On the base
       this blocks and the alarm handler reports "not ok 3" and exits; with
       the fix the add returns and we reach the ok() below. */
    signal(SIGALRM, alarm_handler);
    alarm(10);
    data = make_overview(NARTS + 1, &len);
    added = ovdb_add(ovgroup, NARTS + 1, faketoken, data, len,
                     ARRIVED(NARTS + 1), 0);
    alarm(0);
    free(data);
    ok(added == OVADDCOMPLETED, "ovdb_add returns while a search is open");

    /* With the fix the same open search still returns the rest of the range,
       complete and in order: 2 to NARTS, each once. */
    prev = 1;
    ordered = true;
    while (OVsearch(search, &artnum, &line, &len, &token, &arrived)) {
        if ((int) artnum != prev + 1) {
            ordered = false;
            break;
        }
        prev = (int) artnum;
    }
    OVclosesearch(search);
    ok(ordered && prev == NARTS,
       "open search returns the rest of the range in order");

    data = make_overview(NARTS + 2, &len);
    real_txn_begin = OVDBenv->txn_begin;
    errors_capture();
    OVDBenv->txn_begin = begin_with_failed_commit;
    added = ovdb_add(ovgroup, NARTS + 2, faketoken, data, len,
                     ARRIVED(NARTS + 2), 0);
    OVDBenv->txn_begin = real_txn_begin;
    errors_uncapture();
    ok(commit_attempted && added == OVADDFAILED && errors != NULL
           && strstr(errors, "txn_commit") != NULL
           && strstr(errors, db_strerror(EIO)) != NULL,
       "ovdb_add reports a failed commit");

    errors_capture();
    OVDBenv->txn_begin = fail_begin;
    added = ovdb_add(ovgroup, NARTS + 2, faketoken, data, len,
                     ARRIVED(NARTS + 2), 0);
    OVDBenv->txn_begin = real_txn_begin;
    errors_uncapture();
    free(data);
    ok(added == OVADDFAILED && errors != NULL
           && strstr(errors, "txn_begin") != NULL
           && strstr(errors, db_strerror(EIO)) != NULL,
       "ovdb_add reports the error from txn_begin");
    free(errors);
    errors = NULL;

    /* A search over more than two batches returns each record once, in
       order, with its data. */
    if (!OVgroupadd((char *) manygroup, 1, 0, (char *) "y"))
        bail("OVgroupadd failed");
    for (i = 1; i <= NMANY; i++) {
        data = make_overview(i, &len);
        if (ovdb_add(manygroup, i, faketoken, data, len, ARRIVED(i), 0)
            != OVADDCOMPLETED)
            bail("ovdb_add %d failed", i);
        free(data);
    }
    search = OVopensearch((char *) manygroup, 1, NMANY);
    if (search == NULL)
        bail("OVopensearch failed");
    prev = 0;
    ordered = true;
    while (OVsearch(search, &artnum, &line, &len, &token, &arrived)) {
        if ((int) artnum != prev + 1 || !same_data(artnum, line, len)
            || !same_meta(artnum, &token, arrived)) {
            ordered = false;
            break;
        }
        prev = (int) artnum;
    }
    OVclosesearch(search);
    ok(ordered && prev == NMANY,
       "search across batches returns each record once with all fields");

    /* A search whose calls cycle through asking for the article number
       only, also the token, and also the data reads the batch again from the
       next record whenever a call asks for more of each record than the batch
       holds, and still returns each record once, in order, with its data. */
    search = OVopensearch((char *) manygroup, 1, NMANY);
    if (search == NULL)
        bail("OVopensearch failed");
    prev = 0;
    ordered = true;
    for (i = 0; ordered; i++) {
        bool found;

        if (i % 3 == 0)
            found = OVsearch(search, &artnum, NULL, NULL, NULL, NULL);
        else if (i % 3 == 1)
            found = OVsearch(search, &artnum, NULL, NULL, &token, &arrived);
        else
            found = OVsearch(search, &artnum, &line, &len, &token, &arrived);
        if (!found)
            break;
        if ((int) artnum != prev + 1
            || (i % 3 != 0 && !same_meta(artnum, &token, arrived))
            || (i % 3 == 2 && !same_data(artnum, line, len)))
            ordered = false;
        prev = (int) artnum;
    }
    OVclosesearch(search);
    ok(ordered && prev == NMANY,
       "search cycling through the fields returns each record once");

    /* Removing the group while a search is open ends the search at its next
       batch: it returns the rest of the batch it holds, then finds that the
       group cannot be looked up and drops the next batch. */
    search = OVopensearch((char *) manygroup, 1, NMANY);
    if (search == NULL)
        bail("OVopensearch failed");
    if (!OVsearch(search, &artnum, &line, &len, &token, &arrived))
        bail("first OVsearch returned nothing");
    if (!OVgroupdel((char *) manygroup))
        bail("OVgroupdel failed");
    ordered = (artnum == 1);
    prev = (int) artnum;
    while (OVsearch(search, &artnum, &line, &len, &token, &arrived)) {
        if ((int) artnum != prev + 1) {
            ordered = false;
            break;
        }
        prev = (int) artnum;
    }
    OVclosesearch(search);
    ok(ordered && prev == BATCH,
       "search ends at its next batch after its group is removed");

    /* Removing the group and adding it again while a search is open gives
       the group a new ID.  The search returns the rest of the batch it
       holds, reads its next batch under the old ID, finds the group at the
       new ID, reads that batch again there and goes on with the new group's
       records. */
    if (!OVgroupadd((char *) againgroup, 1, 0, (char *) "y"))
        bail("OVgroupadd failed");
    for (i = 1; i <= NMANY; i++) {
        data = make_overview(i, &len);
        if (ovdb_add(againgroup, i, faketoken, data, len, ARRIVED(i), 0)
            != OVADDCOMPLETED)
            bail("ovdb_add %d failed", i);
        free(data);
    }
    search = OVopensearch((char *) againgroup, 1, NMANY);
    if (search == NULL)
        bail("OVopensearch failed");
    if (!OVsearch(search, &artnum, &line, &len, &token, &arrived))
        bail("first OVsearch returned nothing");
    if (!OVgroupdel((char *) againgroup))
        bail("OVgroupdel failed");
    if (!OVgroupadd((char *) againgroup, 1, 0, (char *) "y"))
        bail("OVgroupadd failed");
    for (i = BATCH + 1; i <= NMANY; i++) {
        data = make_overview(i, &len);
        if (ovdb_add(againgroup, i, faketoken, data, len, REARRIVED(i), 0)
            != OVADDCOMPLETED)
            bail("ovdb_add %d failed", i);
        free(data);
    }
    ordered = (artnum == 1 && arrived == ARRIVED(1));
    prev = (int) artnum;
    while (OVsearch(search, &artnum, &line, &len, &token, &arrived)) {
        if ((int) artnum != prev + 1
            || arrived
                   != (artnum <= BATCH ? ARRIVED(artnum)
                                       : REARRIVED(artnum))) {
            ordered = false;
            break;
        }
        prev = (int) artnum;
    }
    OVclosesearch(search);
    ok(ordered && prev == NMANY,
       "search goes on in its group after the group is removed and added "
       "again");

    /* A leaked transaction can block the next write.  Run this last. */
    check_group_changes();
    OVclose();
#    ifdef HAVE_UNIX_DOMAIN_SOCKETS
    check_long_group_client(argv[0]);
    check_high_fd(argv[0]);
    check_fallback(argv[0]);
#    else
    skip("no Unix domain sockets");
    skip("no Unix domain sockets");
    skip("no Unix domain sockets");
#    endif
    check_expiration();
    check_shm_permissions();
    if (system("/bin/rm -rf ov-tmp") != 0)
        bail("cannot remove ov-tmp");
    return 0;
}

#else /* !HAVE_BDB */

int
main(void)
{
    skip_all("INN built without Berkeley DB (ovdb unavailable)");
}

#endif /* !HAVE_BDB */
