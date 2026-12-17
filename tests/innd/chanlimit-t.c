/* Test suite for the file descriptor bound of the innd channel table. */

#define LIBTEST_NEW_FORMAT 1

#include "portable/system.h"

#include <fcntl.h>
#ifdef HAVE_SYS_TIME_H
#    include <sys/time.h>
#endif
#include <sys/wait.h>

#include "inn/innconf.h"
#include "inn/libinn.h"
#include "inn/messages.h"
#include "tap/basic.h"

#include "../../innd/innd.h"

static void
reader(CHANNEL *cp UNUSED)
{
}

/* Initialize things enough to be able to call channel functions. */
static void
initialize(void)
{
    if (access("../data/etc/inn.conf", F_OK) < 0)
        if (access("data/etc/inn.conf", F_OK) == 0)
            if (chdir("innd") != 0)
                sysbail("cannot cd to innd");
    if (!innconf_read("../data/etc/inn.conf"))
        bail("cannot read inn.conf");
    Log = fopen("/dev/null", "w");
    if (Log == NULL)
        sysbail("cannot open /dev/null");
    gettimeofday(&Now, NULL);
}

/* Test the startup calculation without changing this process's limits. */
static void
check_size(int fdlimit, int selectlimit, int expected)
{
    int size;

    size = CHANtablesize(fdlimit, selectlimit);
    is_int(expected, size, "table size for process limit %d, select limit %d",
           fdlimit, selectlimit);
}

/* Distinguish the expected die() from other failures in the child. */
static int
refused(void)
{
    return 42;
}

/* Create a channel for fd in a child process and return how it ended: its
   exit status, or -1 if it did not exit normally. */
static int
create_in_child(int fd)
{
    pid_t pid;
    int status;

    fflush(stdout);
    fflush(stderr);
    pid = fork();
    if (pid < 0)
        sysbail("cannot fork");
    if (pid == 0) {
        message_fatal_cleanup = refused;
        CHANcreate(fd, CTany, CSwaiting, reader, NULL);
        _exit(0);
    }
    if (waitpid(pid, &status, 0) != pid)
        sysbail("cannot wait for child");
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

/* Fill the channel table with either a held descriptor or the feed's own
   open batch file.  A restart opens the replacement before closing the
   old channel.  Both paths must preserve the order of the records. */
static void
check_file_feed(bool restart)
{
    SITE site = {0};
    ARTDATA article = {0};
    char path[] = "chanlimit.XXXXXX";
    char records[5];
    int batch, last;

    batch = mkstemp(path);
    if (batch < 0)
        sysbail("cannot create batch file");
    last = dup(batch);
    if (last < 0)
        sysbail("cannot reserve last channel descriptor");
    if (!isvalidfd(last)) {
        skip_block(restart ? 3 : 4,
                   "no free descriptor in the select range for a feed");
        close(last);
        close(batch);
        unlink(path);
        return;
    }
    CHANsetup(last + 1);
    Sites = &site;
    nSites = 1;
    /* Allow the second open so it reaches the descriptor check. */
    MaxOutgoing = 2;
    site.Name = "test";
    site.Type = FTfile;
    site.Param = path;
    site.Next = site.Prev = site.Funnel = NOSITE;
    site.Buffered = !restart;
    site.Flushpoint = 2;
    site.FileFlags[0] = FEED_SITE;

    if (restart) {
        close(last);
        if (!SITEsetup(&site) || site.Buffered || site.Channel == NULL)
            bail("cannot open the initial file feed");
    }
    article.Feedsite = "a";
    article.FeedsiteLength = 1;
    SITEsend(&site, &article);
    if (!restart)
        ok(site.Buffered && site.Channel == NULL && site.Buffer.left == 2,
           "feed retains its record when the descriptor is out of range");
    SITEflush(&site, true);
    if (restart) {
        if (!ok(site.Buffered && site.Channel == NULL,
                "restart buffers an open feed when the table is full")) {
            skip_block(2, "cannot retry a feed that failed to buffer");
            goto done;
        }
    } else {
        ok(site.Buffered && site.Channel == NULL && site.Buffer.left == 2,
           "a failed flush preserves the buffered record");
        close(last);
    }

    article.Feedsite = "b";
    SITEsend(&site, &article);
    ok(!site.Buffered && site.Channel != NULL, "file feed retries the open");
    SITEflush(&site, false);
    ok(read(batch, records, sizeof(records)) == 4
           && memcmp(records, "a\nb\n", 4) == 0,
       "both records reach the batch file exactly once and in order");

done:
    close(batch);
    unlink(path);
    free(site.Buffer.data);
    CHANshutdown();
    Sites = NULL;
    nSites = 0;
}

/* An empty path forces a failed open without relying on permissions.
   Count errors to distinguish actual retries from queued records. */
static void
check_feed_retry(void)
{
    SITE site = {0};
    ARTDATA article = {0};
    char path[] = "";
    int i, errors = ErrorCount;

    MaxOutgoing = 1;
    site.Name = "retry";
    site.Type = FTfile;
    site.Param = path;
    site.Funnel = NOSITE;
    site.Buffered = true;
    site.Flushpoint = 6;
    site.FileFlags[0] = FEED_SITE;
    article.Feedsite = "a";
    article.FeedsiteLength = 1;

    /* Three two-byte records per flush interval. */
    for (i = 0; i < 5; i++)
        SITEsend(&site, &article);
    is_int(errors - 1, ErrorCount, "only one attempt after five records");
    SITEsend(&site, &article);
    is_int(errors - 2, ErrorCount, "retry after another flush interval");
    SITEsend(&site, &article);
    SITEflush(&site, true);
    is_int(errors - 3, ErrorCount, "explicit flush retries immediately");
    SITEsend(&site, &article);
    SITEsend(&site, &article);
    is_int(errors - 3, ErrorCount, "wait for a full interval after a flush");
    SITEsend(&site, &article);
    is_int(errors - 4, ErrorCount, "automatic retries resume after a flush");
    is_int(20, site.Buffer.left, "all ten records remain buffered");

    ErrorCount = errors;
    free(site.Buffer.data);
}

int
main(void)
{
    int low, high;
    CHANNEL *cp;

    plan(32);
    initialize();
    message_handlers_notice(0);
    alarm(30);

    /* A high process limit alone must not restrict files or children. */
    innconf->maxconnections = 50;
    MaxOutgoing = 0;
    check_size(512, 1024, 512);
    check_size(1024, 1024, 1024);
    check_size(4096, 1024, 1024);

    /* Limit large allocations without changing the process limit. */
    check_size(5000, 8192, 5000);
    check_size(8192, 8192, 5000);
    innconf->maxconnections = 6000;
    MaxOutgoing = 10;
    check_size(8192, 8192, 6030);
    check_size(5500, 8192, 5500);
    innconf->maxconnections = 9000;
    check_size(16384, 8192, 8192);

    /* Preserve room for the tradindexed cache and its cache-miss open.  Size
       the cache from the full usable range, not the smaller initial estimate.
     */
    innconf->enableoverview = true;
    free(innconf->ovmethod);
    innconf->ovmethod = xstrdup("tradindexed");
    innconf->overcachesize = 128;
    innconf->maxconnections = 4980;
    MaxOutgoing = 0;
    check_size(8192, 8192, 5258);
    innconf->maxconnections = 4900;
    MaxOutgoing = 100;
    check_size(8192, 8192, 5278);
    innconf->maxconnections = 4980;
    MaxOutgoing = 0;
    innconf->overcachesize = 1500;
    check_size(8192, 8192, 8002);
    innconf->overcachesize = 2000;
    check_size(8192, 8192, 8192);
    free(innconf->ovmethod);
    innconf->ovmethod = xstrdup("buffindexed");
    check_size(8192, 8192, 5000);

    /* Two descriptors, low < high.  A table of high entries has room for low
       but not for high, which is one past its last entry. */
    low = open("/dev/null", O_RDWR);
    if (low < 0)
        sysbail("cannot open /dev/null");
    high = fcntl(low, F_DUPFD, low + 1);
    if (high < 0)
        sysbail("cannot duplicate descriptor");
    CHANsetup(high);

    /* A descriptor inside the table is admitted and used as before. */
    ok(CHANaccept(low, "test"), "descriptor inside the table is admitted");
    cp = CHANcreate(low, CTany, CSwaiting, reader, NULL);
    is_int(low, cp->fd, "channel created for descriptor inside the table");
    is_int(CTany, cp->Type, "channel type set");

    /* An accepted descriptor outside the table is closed without stopping
       innd.  CHANcreate still enforces the bound as an internal invariant. */
    ok(!CHANaccept(high, "test"),
       "accepted descriptor outside the table is refused");
    errno = 0;
    ok(fcntl(high, F_GETFD) < 0 && errno == EBADF,
       "refused descriptor is closed");
    is_int(42, create_in_child(high),
           "creating an out-of-range channel remains fatal");

    /* CHANshutdown() also closes low, whose channel is still open. */
    CHANshutdown();
    check_file_feed(false);
    check_file_feed(true);
    check_feed_retry();
    return 0;
}
