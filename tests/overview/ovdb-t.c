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
**  range still comes back complete and in order.
**
**  Berkeley DB only; skips when INN was built without it.  Single process:
**  no fork, no history, no expire.
*/

#include "portable/system.h"

#include <fcntl.h>
#include <pwd.h>
#include <signal.h>
#include <sys/stat.h>
#include <time.h>

#include "inn/innconf.h"
#include "inn/libinn.h"
#include "inn/messages.h"
#include "inn/ov.h"
#include "inn/storage.h"
#include "tap/basic.h"

#include "../storage/ovdb/ovdb.h"

#ifdef HAVE_BDB

static const TOKEN faketoken = {1, 1, ""};
static const char ovgroup[] = "test.ovdb";
#define NARTS 10

/* A second group with more records than one batch of ovdb_search holds (64),
   to check that a search returns each record once, in order, across batches. */
static const char manygroup[] = "test.ovdb.many";
#define NMANY 150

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
    innconf->runasuser = xstrdup(pw != NULL ? pw->pw_name : "news");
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

int
main(void)
{
    void *search;
    ARTNUM artnum;
    char *data, *line;
    int len, i, prev;
    time_t arrived;
    TOKEN token;
    bool added, ordered;
    FILE *conf;

    /* Fresh ovdb environment under ov-tmp/, direct mode (no ovdb_server). */
    if (system("/bin/rm -rf ov-tmp && mkdir ov-tmp") != 0)
        sysbail("cannot create ov-tmp");
    conf = fopen("ov-tmp/ovdb.conf", "w");
    if (conf == NULL)
        sysbail("cannot write ov-tmp/ovdb.conf");
    fputs("readserver false\n", conf);
    fclose(conf);

    fake_innconf();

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

    test_init(5);

    if (!OVgroupadd((char *) ovgroup, 1, 0, (char *) "y"))
        bail("OVgroupadd failed");
    for (i = 1; i <= NARTS; i++) {
        data = make_overview(i, &len);
        if (!ovdb_add(ovgroup, i, faketoken, data, len, time(NULL), 0))
            bail("ovdb_add %d failed", i);
        free(data);
    }
    ok(1, true);

    /* Reader: open a search over the whole range and fetch one record,
       leaving the search open (on the base this holds a page read lock). */
    search = OVopensearch((char *) ovgroup, 1, NARTS);
    if (search == NULL)
        bail("OVopensearch failed");
    if (!OVsearch(search, &artnum, &line, &len, &token, &arrived))
        bail("first OVsearch returned nothing");
    ok(2, artnum == 1);

    /* Writer: add one more article while the search is open.  On the base
       this blocks and the alarm handler reports "not ok 3" and exits; with
       the fix the add returns and we reach the ok() below. */
    signal(SIGALRM, alarm_handler);
    alarm(10);
    data = make_overview(NARTS + 1, &len);
    added = ovdb_add(ovgroup, NARTS + 1, faketoken, data, len, time(NULL), 0);
    alarm(0);
    free(data);
    ok(3, added);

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
    ok(4, ordered && prev == NARTS);

    /* A search over more than two batches returns each record once, in
       order, with its data. */
    if (!OVgroupadd((char *) manygroup, 1, 0, (char *) "y"))
        bail("OVgroupadd failed");
    for (i = 1; i <= NMANY; i++) {
        data = make_overview(i, &len);
        if (!ovdb_add(manygroup, i, faketoken, data, len, time(NULL), 0))
            bail("ovdb_add %d failed", i);
        free(data);
    }
    search = OVopensearch((char *) manygroup, 1, NMANY);
    if (search == NULL)
        bail("OVopensearch failed");
    prev = 0;
    ordered = true;
    while (OVsearch(search, &artnum, &line, &len, &token, &arrived)) {
        if ((int) artnum != prev + 1 || len <= 0) {
            ordered = false;
            break;
        }
        prev = (int) artnum;
    }
    OVclosesearch(search);
    ok(5, ordered && prev == NMANY);

    OVclose();
    if (system("/bin/rm -rf ov-tmp") < 0)
        sysdie("cannot rm ov-tmp");
    return 0;
}

#else /* !HAVE_BDB */

int
main(void)
{
    skip_all("INN built without Berkeley DB (ovdb unavailable)");
}

#endif /* !HAVE_BDB */
