/* Check when expire resumes innd after it has paused the server. */

#define LIBTEST_NEW_FORMAT 1

#include "portable/system.h"

#include "portable/uio.h"

#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <pwd.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>

#include "inn/history.h"
#include "inn/inndcomm.h"
#include "inn/libinn.h"
#include "inn/vector.h"
#include "tap/basic.h"

int expire_main(int, char **);
static FILE *open_removal(const char *, const char *);
static int close_removal(FILE *);
static int sync_removal(int);
#define main   expire_main
#define fopen  open_removal
#define fclose close_removal
#define fsync  sync_removal
#include "../../expire/expire.c"
#undef fsync
#undef fclose
#undef fopen
#undef main

/* expire changes its directory, so all of its paths have to be absolute. */
static char *commands, *newdir, *removal_path;
static const char *history_method;
static bool server_paused;
static bool removal_test;
static int removal_pipe[2] = {-1, -1};
static enum removal_error {
    NO_FAILURE,
    WRITE_FAILURE,
    FLUSH_FAILURE,
    SYNC_FAILURE,
    CLOSE_FAILURE,
    UNLINK_ERROR,
    CANCEL_FAILURE
} removal_failure;

/* Keep the descriptor allocated while making writes fail portably. */
static void
make_readonly(FILE *file)
{
    int fd = open("/dev/null", O_RDONLY);

    if (fd < 0 || dup2(fd, fileno(file)) < 0)
        _exit(9);
    close(fd);
}

static FILE *
open_removal(const char *path, const char *mode)
{
    FILE *file;

    /* Exercise a piped -z without depending on /dev/stdout. */
    if (removal_pipe[1] >= 0 && strcmp(path, removal_path) == 0) {
        close(removal_pipe[0]);
        return fdopen(removal_pipe[1], "w");
    }
    file = fopen(path, mode);
    if (file != NULL && removal_test && strcmp(path, removal_path) == 0) {
        if (setvbuf(file, NULL,
                    removal_failure == WRITE_FAILURE ? _IONBF : _IOFBF, BUFSIZ)
            != 0)
            _exit(9);
        if (removal_failure == WRITE_FAILURE
            || removal_failure == FLUSH_FAILURE)
            make_readonly(file);
    }
    return file;
}

static int
sync_removal(int fd)
{
    static off_t synced;
    struct stat st;

    /* Both tokens fit in the stdio buffer.  A sync before flushing it
       or a second sync without new output would be a bug. */
    if (fstat(fd, &st) < 0 || !S_ISREG(st.st_mode) || st.st_size <= synced)
        _exit(9);
    synced = st.st_size;
    if (removal_failure == SYNC_FAILURE) {
        /* EINVAL must still fail expiry on a regular file. */
        errno = EINVAL;
        return -1;
    }
    return fsync(fd);
}

static int
close_removal(FILE *file)
{
    if (removal_test && removal_failure == CLOSE_FAILURE
        && file == EXPunlinkfile) {
        /* Report a close error after the pending output was written. */
        fclose(file);
        errno = EIO;
        return EOF;
    }
    return fclose(file);
}

/* Record the commands sent to the server. */
static void
record(const char *command)
{
    FILE *f = fopen(commands, "a");

    if (f == NULL || fprintf(f, "%s ", command) < 0 || fclose(f) == EOF)
        _exit(9);
}

int
ICCopen(void)
{
    return 0;
}

int
ICCclose(void)
{
    return 0;
}

int
ICCreserve(const char *reason UNUSED)
{
    return 0;
}

int
ICCpause(const char *reason UNUSED)
{
    record("pause");
    server_paused = true;
    return 0;
}

int
ICCgo(const char *reason UNUSED)
{
    record("go");
    if (!server_paused)
        return 1;
    server_paused = false;
    return 0;
}

static void
write_file(const char *path, const char *text)
{
    FILE *f = fopen(path, "w");

    if (f == NULL || fputs(text, f) == EOF || fclose(f) == EOF)
        sysbail("cannot write %s", path);
}

static void
prepare_history(const char *config, const char *method)
{
    struct history *h;
    char *text = concat(config, "hismethod: ", method, "\n", (char *) 0);

    history_method = method;
    write_file("etc/inn.conf", text);
    free(text);
    h = HISopen("db/history", method, HIS_CREAT | HIS_RDWR);
    if (h == NULL || !HISremember(h, "<1@example.com>", time(NULL), time(NULL))
        || !HISclose(h))
        bail("cannot create %s history", method);
}

/* Run expire with the given options and output selection ("", -d or -f),
   and compare the commands. */
static void
test_expire(const char *output, const char *options, const char *expected,
            bool marker, bool marker_failure)
{
    const char *marker_path = "db/history.n.done";
    char *args = concat("expire ", options, (char *) 0);
    struct vector *argv = vector_split_space(args, NULL);
    struct stat st;
    char *label = concat(history_method, ": expire ", output, options,
                         removal_pipe[1] >= 0 ? " -z (pipe)"
                         : removal_test       ? " -z"
                                              : "",
                         removal_failure == CANCEL_FAILURE  ? " (cancel error)"
                         : removal_failure == UNLINK_ERROR  ? " (unlink error)"
                         : removal_failure == WRITE_FAILURE ? " (write error)"
                         : removal_failure == FLUSH_FAILURE ? " (flush error)"
                         : removal_failure == SYNC_FAILURE  ? " (sync error)"
                         : removal_failure == CLOSE_FAILURE ? " (close error)"
                                                            : "",
                         (char *) 0);
    char buffer[64] = "";
    FILE *f;
    int status;
    pid_t child;

    if (strcmp(output, "-d") == 0) {
        vector_add(argv, "-d");
        vector_add(argv, newdir);
        marker_path = "new/history.n.done";
    } else if (strcmp(output, "-f") == 0) {
        vector_add(argv, "-f");
        vector_add(argv, "alternate");
        marker_path = "db/alternate.n.done";
    }
    if (removal_test) {
        vector_add(argv, "-z");
        vector_add(argv, removal_path);
    }
    unlink(commands);
    unlink(marker_path);
    if (marker_failure && mkdir(marker_path, 0755) < 0)
        sysbail("cannot create marker failure fixture");
    vector_resize(argv, argv->count + 1);
    argv->strings[argv->count] = NULL;
    fflush(stdout);
    child = fork();
    if (child < 0)
        sysbail("cannot fork");
    if (child == 0) {
        alarm(10);
        /* Keep the output of expire out of the test results. */
        if (freopen("/dev/null", "w", stdout) == NULL)
            _exit(9);
        if (removal_failure == WRITE_FAILURE
            && freopen("warnings", "w", stderr) == NULL)
            _exit(9);
        exit(expire_main((int) argv->count, argv->strings));
    }
    alarm(15);
    if (waitpid(child, &status, 0) != child)
        sysbail("cannot wait for expire");
    alarm(0);
    is_int(marker_failure || removal_failure != NO_FAILURE ? 1 << 8 : 0,
           status, "%s: exit status%s", label,
           marker_failure ? " after marker failure" : "");
    f = fopen(commands, "r");
    if (f != NULL) {
        if (fgets(buffer, sizeof(buffer), f) == NULL)
            buffer[0] = '\0';
        fclose(f);
    }
    is_string(expected, buffer, "%s: server commands", label);
    if (removal_failure == WRITE_FAILURE) {
        int warnings = 0;

        f = fopen("warnings", "r");
        if (f == NULL)
            sysbail("cannot read expire warnings");
        while (fgets(buffer, sizeof(buffer), f) != NULL)
            if (strstr(buffer, "cannot write to -z file") != NULL)
                warnings++;
        fclose(f);
        unlink("warnings");
        is_int(1, warnings, "%s: stop writing after the first error", label);
    }
    is_bool(marker, stat(marker_path, &st) == 0 && S_ISREG(st.st_mode),
            "%s: done file", label);
    if (marker_failure && rmdir(marker_path) < 0)
        sysbail("cannot remove marker failure fixture");
    vector_free(argv);
    free(args);
    free(label);
}

/* Check the actual list, since a remembered Message-ID alone cannot
   schedule a stranded article for removal on the next run. */
static bool
listed(TOKEN first, TOKEN second)
{
    char line[128], one[128], two[128];
    FILE *f;
    int n = 0, m = 0, total = 0;
    bool valid;

    if (removal_pipe[1] >= 0) {
        close(removal_pipe[1]);
        f = fdopen(removal_pipe[0], "r");
    } else
        f = fopen(removal_path, "r");
    if (f == NULL)
        return false;
    /* The two history methods need not visit the articles in order. */
    snprintf(one, sizeof(one), "%s\n", TokenToText(first));
    snprintf(two, sizeof(two), "%s\n", TokenToText(second));
    while (fgets(line, sizeof(line), f) != NULL) {
        total++;
        if (strcmp(line, one) == 0)
            n++;
        if (strcmp(line, two) == 0)
            m++;
    }
    valid = total == 2 && n == 1 && m == 1 && !ferror(f);
    fclose(f);
    return valid;
}

static TOKEN
store_article(const char *id, const char *groups, time_t arrived)
{
    char data[256];
    struct iovec iov;
    ARTHANDLE article = ARTHANDLE_INITIALIZER;
    TOKEN token;

    snprintf(data, sizeof(data),
             "Path: example.com!not-for-mail\r\nMessage-ID: %s\r\n"
             "Newsgroups: example.test\r\nXref: example.com %s\r\n\r\n"
             "Body\r\n.\r\n",
             id, groups);
    iov.iov_base = data;
    iov.iov_len = strlen(data);
    article.type = TOKEN_EMPTY;
    article.data = data;
    article.len = iov.iov_len;
    article.iov = &iov;
    article.iovcnt = 1;
    article.arrived = arrived;
    article.groups = (char *) groups;
    article.groupslen = strlen(article.groups);
    token = SMstore(article);
    if (token.type == TOKEN_EMPTY)
        bail("cannot store article: %s", SMerrorstr);
    return token;
}

/* With two expiring articles in one batch, a failed first write must stop
   further writes, and retrying must list both articles exactly once. */
static void
test_removal(const char *config, const char *method, const char *output)
{
    const char *first = "<expired@example.com>";
    const char *second = "<another@example.com>";
    const char *remembered = "<remembered@example.com>";
    TOKEN token, other, saved;
    struct history *h;
    time_t arrived = time(NULL) - 30 * 86400;
    bool rw = true;
    const char *expected = strcmp(method, "hisv6") == 0 ? "pause go " : "";
    bool retry =
        removal_failure != NO_FAILURE && removal_failure != CLOSE_FAILURE;

    prepare_history(config, method);
    write_file("etc/expire.ctl", "/remember/:10\n0:1:10:never\n");
    if (!innconf_read(NULL) || !SMsetup(SM_RDWR, &rw) || !SMinit())
        bail("cannot initialize storage");
    unlink("spool/example/test/1");
    unlink("spool/example/test/2");
    token = store_article(first, "example.test:1", arrived);
    other = store_article(second, "example.test:2", arrived);
    SMshutdown();
    innconf_free(innconf);
    innconf = NULL;
    h = HISopen("db/history", method, HIS_RDWR);
    if (h == NULL || !HISremember(h, remembered, arrived, arrived)
        || !HISwrite(h, first, arrived, arrived, 0, &token)
        || !HISwrite(h, second, arrived, arrived, 0, &other) || !HISclose(h))
        bail("cannot add expiring article to history");

    removal_test = true;
    /* Suppressing history output still requires checking the list. */
    if (removal_failure == SYNC_FAILURE && output[0] == '\0'
        && strcmp(method, "hisv6") == 0)
        test_expire("", " -x", "pause go ", false, false);
    /* Only a close error is detected after the hisv6 pause. */
    if (removal_pipe[1] >= 0)
        test_expire(output, " -n", "", false, false);
    else
        test_expire(output, "", retry ? "" : expected, false, false);
    h = HISopen("db/history", method, HIS_RDONLY);
    if (h == NULL)
        bail("cannot reopen live history");
    ok(HIScheck(h, "<1@example.com>"),
       "%s: expire %s -z: recent entry retained", method, output);
    /* A failed first write leaves no token changes to apply.  SQLite
       must still stop before deleting old remembered entries. */
    is_bool(retry || output[0] != '\0', HIScheck(h, remembered),
            "%s: expire %s -z: old remembered entry in live history", method,
            output);
    if (retry || output[0] != '\0')
        ok(HISlookup(h, first, NULL, NULL, NULL, &saved)
               && memcmp(&saved, &token, sizeof(token)) == 0
               && HISlookup(h, second, NULL, NULL, NULL, &saved)
               && memcmp(&saved, &other, sizeof(other)) == 0,
           "%s: expire %s -z: live history still has both tokens", method,
           output);
    else
        ok(!HIScheck(h, first) && !HIScheck(h, second),
           "%s: expire -z: old entries expired", method);
    HISclose(h);
    ok(access("spool/example/test/1", F_OK) == 0
           && access("spool/example/test/2", F_OK) == 0,
       "%s: expire %s -z: articles await delayed removal", method, output);
    if (retry) {
        enum removal_error failure = removal_failure;

        removal_failure = NO_FAILURE;
        test_expire("", "", expected, false, false);
        removal_failure = failure;
    }
    ok(listed(token, other), "%s: expire %s -z: %s lists both articles",
       method, output,
       removal_pipe[1] >= 0 ? "pipe"
       : retry              ? "retry"
                            : "file");
    removal_test = false;
}

/* A non-directory in the timehash path causes ENOTDIR even as root.
   The other two tokens name a removable article and a missing one. */
static void
test_unlink(const char *config, const char *method)
{
    const char *id = "<blocked@example.com>";
    const char *other = "<other@example.com>";
    const char *gone = "<gone@example.com>";
    const char *block = "spool/time-00/00/01";
    const char *path = "spool/time-00/00/00/0000-0000";
    TOKEN token = TextToToken("@020000000100000000000000000000000000@");
    TOKEN live = TextToToken("@020000000000000000000000000000000000@");
    TOKEN missing = TextToToken("@020000000000000100000000000000000000@");
    TOKEN saved;
    time_t arrived = time(NULL) - 30 * 86400;
    const char *expected = strcmp(method, "hisv6") == 0 ? "pause go " : "";
    struct history *h;

    prepare_history(config, method);
    write_file("etc/storage.conf",
               "method timehash { newsgroups: * class: 0 }\n");
    write_file("etc/expire.ctl", "/remember/:10\n0:1:10:never\n");
    write_file(block, "");
    write_file(path, "article\n");
    h = HISopen("db/history", method, HIS_RDWR);
    if (h == NULL || !HISwrite(h, id, arrived, arrived, 0, &token)
        || !HISwrite(h, other, arrived, arrived, 0, &live)
        || !HISwrite(h, gone, arrived, arrived, 0, &missing) || !HISclose(h))
        bail("cannot write timehash tokens to history");

    removal_failure = UNLINK_ERROR;
    if (strcmp(method, "hisv6") == 0) {
        /* news.daily installs this history and resumes the server. */
        test_expire("-d", "", "pause ", true, false);
        h = HISopen("new/history.n", method, HIS_RDONLY);
        if (h == NULL)
            bail("cannot open alternate history");
        ok(HISlookup(h, id, NULL, NULL, NULL, &saved)
               && memcmp(&saved, &token, sizeof(token)) == 0,
           "the alternate history keeps the blocked token");
        ok(!HIScheck(h, other) && !HIScheck(h, gone),
           "the alternate history drops the other expired tokens");
        HISclose(h);
    }
    test_expire("", "", expected, false, false);
    h = HISopen("db/history", method, HIS_RDONLY);
    if (h == NULL)
        bail("cannot reopen live history");
    ok(HISlookup(h, id, NULL, NULL, NULL, &saved)
           && memcmp(&saved, &token, sizeof(token)) == 0,
       "%s: keep the token after an unlink error", method);
    ok(!HIScheck(h, other) && access(path, F_OK) < 0 && errno == ENOENT,
       "%s: remove the other article and its token", method);
    ok(!HIScheck(h, gone), "%s: drop the missing article's token", method);
    HISclose(h);

    if (strcmp(method, "hisv6") == 0)
        test_expire("-f", "", "pause ", true, false);
    if (unlink(block) < 0)
        sysbail("cannot unblock timehash path");
    removal_failure = NO_FAILURE;
    test_expire("", "", expected, false, false);
    h = HISopen("db/history", method, HIS_RDONLY);
    ok(h != NULL && !HIScheck(h, id), "%s: retry drops the token after ENOENT",
       method);
    if (h != NULL)
        HISclose(h);
}

/* Block the CAF file even as root, then retry after it is gone. */
static void
test_cancel(const char *config, const char *method)
{
    const char *id = "<queued@example.com>";
    const char *path = "spool/timecaf-00/00/0000.CF";
    TOKEN token = TextToToken("@040000000000000100000000000000000000@");
    TOKEN saved;
    time_t arrived = time(NULL) - 30 * 86400;
    struct history *h;

    prepare_history(config, method);
    write_file("etc/storage.conf",
               "method timecaf { newsgroups: * class: 0 }\n");
    write_file("etc/expire.ctl", "/remember/:10\n0:1:10:never\n");
    if (mkdir(path, 0755) < 0)
        sysbail("cannot block CAF file");
    h = HISopen("db/history", method, HIS_RDWR);
    if (h == NULL || !HISwrite(h, id, arrived, arrived, 0, &token)
        || !HISclose(h))
        bail("cannot write queued article to history");

    removal_failure = CANCEL_FAILURE;
    if (strcmp(method, "hisv6") == 0)
        test_expire("", " -x", "pause go ", false, false);
    test_expire("", "", "", false, false);
    h = HISopen("db/history", method, HIS_RDONLY);
    ok(h != NULL && HISlookup(h, id, NULL, NULL, NULL, &saved)
           && memcmp(&saved, &token, sizeof(token)) == 0,
       "%s: keep the token after a failed timecaf flush", method);
    if (h != NULL)
        HISclose(h);

    if (rmdir(path) < 0)
        sysbail("cannot unblock CAF file");
    removal_failure = NO_FAILURE;
    test_expire("", "", strcmp(method, "hisv6") == 0 ? "pause go " : "", false,
                false);
    h = HISopen("db/history", method, HIS_RDONLY);
    ok(h != NULL && !HIScheck(h, id),
       "%s: retry drops the token once the article is gone", method);
    if (h != NULL)
        HISclose(h);
}

int
main(void)
{
    static const char *const dirs[] = {"etc",
                                       "db",
                                       "new",
                                       "spool",
                                       "spool/time-00",
                                       "spool/time-00/00",
                                       "spool/time-00/00/00",
                                       "spool/timecaf-00",
                                       "spool/timecaf-00/00"};
    const int sqlite_checks = 4 * 3 + 5 * 8 + 3 * 3 + 1;
    char *tmpdir, *start, *cwd, *config, *inn_conf;
    struct passwd *pwd = getpwuid(geteuid());
    struct group *grp = getgrgid(getegid());
    size_t i;

    if (pwd == NULL || grp == NULL)
        skip_all("current user or group has no name");
    plan(13 * 3 + 14 * 8 + 9 * 3 + 3 + sqlite_checks + 2 * (8 + 10) + 8
         + 2 * 3);

    start = getcwd(NULL, 0);
    tmpdir = test_tmpdir();
    if (chdir(tmpdir) < 0)
        sysbail("cannot enter %s", tmpdir);
    for (i = 0; i < ARRAY_SIZE(dirs); i++)
        if (mkdir(dirs[i], 0755) < 0)
            sysbail("cannot create %s", dirs[i]);
    cwd = getcwd(NULL, 0);
    if (start == NULL || cwd == NULL)
        sysbail("cannot get working directory");
    xasprintf(&config,
              "domain: example.com\nmta: \"/bin/false\"\n"
              "enableoverview: false\ngroupbaseexpiry: false\n"
              "runasuser: \"%s\"\nrunasgroup: \"%s\"\npathnews: \"%s\"\n"
              "pathspool: \"%s/spool\"\npathdb: \"%s/db\"\n"
              "pathhistory: \"%s/db\"\npatharticles: \"%s/spool\"\n",
              pwd->pw_name, grp->gr_name, cwd, cwd, cwd, cwd, cwd);
    write_file("etc/storage.conf",
               "method tradspool { newsgroups: * class: 0 }\n");
    write_file("etc/expire.ctl", "/remember/:10\n*:A:1:10:never\n");
    write_file("db/active", "example.test 2 0 y\n");
    commands = concatpath(cwd, "commands");
    newdir = concatpath(cwd, "new");
    removal_path = concatpath(cwd, "remove.list");
    inn_conf = concatpath(cwd, "etc/inn.conf");
    if (setenv("INNCONF", inn_conf, 1) < 0)
        sysbail("cannot set INNCONF");
    prepare_history(config, "hisv6");

    /* The caller installs a history made with -d or -f and resumes innd. */
    test_expire("-d", "", "pause ", true, false);
    test_expire("-d", " -n", "", true, false);
    test_expire("-d", " -t", "pause go ", false, false);
    test_expire("-d", " -x", "pause go ", false, false);
    test_expire("", "", "pause go ", false, false);
    test_expire("", " -t", "pause go ", false, false);
    test_expire("", " -x", "pause go ", false, false);
    test_expire("-d", "", "pause go ", false, true);
    test_expire("-f", "", "pause ", true, false);
    test_expire("-f", " -n", "", true, false);
    test_expire("-f", " -t", "pause go ", false, false);
    test_expire("-f", " -x", "pause go ", false, false);
    test_expire("-f", "", "pause go ", false, true);

    test_removal(config, "hisv6", "");
    /* Both token lines fit in the pipe until the child exits. */
    if (pipe(removal_pipe) < 0)
        sysbail("cannot create removal pipe");
    test_removal(config, "hisv6", "");
    removal_pipe[1] = -1;
    for (removal_failure = WRITE_FAILURE; removal_failure <= CLOSE_FAILURE;
         removal_failure++) {
        test_removal(config, "hisv6", "");
        test_removal(config, "hisv6", "-d");
        test_removal(config, "hisv6", "-f");
    }
    removal_failure = NO_FAILURE;

#ifdef HAVE_SQLITE3
    /* In-place expiry never pauses the server.  A go would fail because
       innd is already running, making a successful expire report failure.
       Tracing ignores alternate-output options for this history method. */
    prepare_history(config, "hissqlite");
    test_expire("", "", "", false, false);
    test_expire("", " -t", "", false, false);
    test_expire("-d", " -t", "", false, false);
    test_expire("-f", " -t", "", false, false);
    for (removal_failure = NO_FAILURE; removal_failure <= CLOSE_FAILURE;
         removal_failure++)
        test_removal(config, "hissqlite", "");
    removal_failure = NO_FAILURE;
    test_unlink(config, "hissqlite");
    test_cancel(config, "hissqlite");
#else
    skip_block(sqlite_checks + 8 + 10, "SQLite support not compiled");
#endif

    test_unlink(config, "hisv6");
    test_cancel(config, "hisv6");
    if (system("rm -rf etc db new spool commands remove.list") != 0)
        sysdiag("cannot remove test files");
    if (chdir(start) < 0)
        sysbail("cannot return to %s", start);
    test_tmpdir_free(tmpdir);
    free(commands);
    free(newdir);
    free(removal_path);
    free(inn_conf);
    free(config);
    free(cwd);
    free(start);
    return 0;
}
