/* Test suite for general channel handling. */

#include "portable/system.h"

#include <errno.h>
#include <fcntl.h>
#ifdef HAVE_SYS_TIME_H
#    include <sys/time.h>
#endif
#include <time.h>

#include "inn/buffer.h"
#include "inn/concat.h"
#include "inn/innconf.h"
#include "inn/libinn.h"
#include "tap/basic.h"

#include "../../innd/innd.h"
#include "../../lib/feed.h"
#include "fakeinnd.h"

/* Prototypes. */
static void reader(CHANNEL *cp UNUSED);
static void writedone(CHANNEL *cp UNUSED);
static void wakeup(CHANNEL *cp UNUSED);
static void test_close_nntp(void);
static void test_wip(void);

static struct buffer original_input;
static struct timeval elapsed;
static bool checkpoint_ok, duration_ok, flush_ok;
static char *status_file;

static void __attribute__((__format__(printf, 2, 0)))
record_duration(size_t length UNUSED, const char *fmt, va_list args,
                int error UNUSED)
{
    char line[SMBUF];

    vsnprintf(line, sizeof(line), fmt, args);
    if (strstr(line, " checkpoint seconds 0 ") != NULL)
        checkpoint_ok = true;
    if (strstr(line, " closed seconds 0 ") != NULL)
        duration_ok = true;
}

bool chan_test_flush(FLUSHTYPE);
struct timeval chan_test_now(void);
void *chan_test_realloc(void *, size_t, const char *, int);

struct timeval
chan_test_now(void)
{
    return elapsed;
}

/* Catch storage flushes by the main loop itself, not those by ICDwrite when
   no channel is active. */
bool
chan_test_flush(FLUSHTYPE type)
{
    flush_ok = (type == SM_ALL);
    return true;
}

/* Keep the old input allocation live until the test has checked which
   pointers moved.  All other channel allocations use the normal allocator. */
void *
chan_test_realloc(void *p, size_t size, const char *file, int line)
{
    char *replacement;

    if (original_input.data == NULL || p != original_input.data)
        return x_realloc(p, size, file, line);
    replacement = xmalloc(size);
    memcpy(replacement, p, original_input.used);
    return replacement;
}

/* Initialize things enough to be able to call channel functions.  This only
   has to be called once. */
static void
initialize(void)
{
    if (access("../data/etc/inn.conf", F_OK) < 0)
        if (access("data/etc/inn.conf", F_OK) == 0)
            if (chdir("innd") != 0)
                sysdie("cannot cd to innd");
    if (!innconf_read("../data/etc/inn.conf"))
        exit(1);
    Log = fopen("/dev/null", "w");
    if (Log == NULL)
        sysdie("cannot open /dev/null");
    free(innconf->pathlog);
    innconf->pathlog = xstrdup("chan-XXXXXX");
    if (mkdtemp(innconf->pathlog) == NULL)
        sysdie("cannot create status directory");
    status_file = concatpath(innconf->pathlog, "inn.status");
    innconf->htmlstatus = false;
    innconf->status = 10;
    TimeOut.tv_sec = 5;
    CHANsetup(test_channel_limit(32));
    gettimeofday(&Now, NULL);
}

/* This just gets things started.  Then we call CHANreadloop, which should
   dispatch control to writedone, where we create a new channel to read what
   we just wrote and go to sleep.  The reader function verifies the data was
   written out correctly and then wakes up the first channel to test the sleep
   and wakeup functionality. */
int
main(void)
{
    int fd;
    CHANNEL *cp;

    test_init(53);
    initialize();
    message_handlers_notice(0);

    /* If we lose on waking up a sleeping channel, this will finish off
       matters before we wake up anyway. */
    alarm(5);

    fd = open("output", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0)
        sysdie("cannot create output");
    if (!isvalidfd(fd))
        sysdie("file descriptor %d too high (see rlimitnofile in inn.conf)",
               fd);
    cp = CHANcreate(fd, CTany, CSwriting, reader, writedone);
    ok_int(1, fd, cp->fd);
    ok_int(2, CTany, cp->Type);
    ok_int(3, CSwriting, cp->State);
    ok(4, !CHANsleeping(cp));
    WCHANset(cp, "some output", strlen("some output"));
    WCHANadd(cp);
    CHANreadloop();

    /* NOTREACHED */
    /* CHANreadloop should never return. */
    die("fell through main");
    return 1;
}

static void
writedone(CHANNEL *cp)
{
    CHANNEL *newcp;
    int fd;

    ok(5, access(status_file, F_OK) < 0 && errno == ENOENT);
    ok_int(6, cp->Out.left, 0);
    close(cp->fd);
    cp->fd = -1;
    fd = open("output", O_RDONLY | O_EXCL);
    if (fd < 0)
        sysdie("cannot open output");
    if (!isvalidfd(fd))
        sysdie("file descriptor %d too high (see rlimitnofile in inn.conf)",
               fd);
    newcp = CHANcreate(fd, CTany, CSgetbody, reader, NULL);
    RCHANadd(newcp);
    ok(7, !CHANsleeping(newcp));
    SCHANadd(cp, 60, &Now, wakeup, xstrdup("some random text"));
    ok(8, CHANsleeping(cp));

    /* The next pass through CHANreadloop must update the channel clock
       before recording activity on the reader.  As this is later than
       TimeOut, it must also sync history and flush storage. */
    elapsed.tv_sec = 10;
}

static void
reader(CHANNEL *cp)
{
    static char external_header[] = "generated";

    ok(9, cp->LastActiveTick == 10);
    ok_int(10, strlen("some output"), CHANreadtext(cp));
    ok_int(11, strlen("some output"), cp->In.used);
    /* FIXME: As long as the In buffer does not use the normal meanings of
       .used and .left, we cannot use buffer_append.
       buffer_append(&cp->In, "", 1); */
    memcpy(cp->In.data + cp->In.used, "", 1);
    cp->In.used++;
    cp->In.left--;
    ok_string(12, "some output", cp->In.data);

    /* Force the input buffer to grow while parsed header pointers refer into
       it.  Their offsets must survive, while generated data stays external. */
    cp->State = CSgetheader;
    cp->Data.BytesHeader = cp->In.data + 2;
    cp->Data.HdrContent[HDR__SUBJECT].Value = cp->In.data + 5;
    cp->Data.HdrContent[HDR__KEYWORDS].Value = external_header;
    memset(cp->In.data + cp->In.used, 0, cp->In.size - cp->In.used);
    cp->In.used = cp->In.size;
    original_input = cp->In;
    cp->Data.HdrContent[HDR__ORGANIZATION].Value =
        original_input.data + original_input.used;
    ok_int(13, 0, CHANreadtext(cp));
    ok(14, cp->In.size > original_input.size
               && cp->In.data != original_input.data);
    ok(15, cp->Data.BytesHeader == cp->In.data + 2);
    ok(16, cp->Data.HdrContent[HDR__SUBJECT].Value == cp->In.data + 5);
    ok(17, cp->Data.HdrContent[HDR__KEYWORDS].Value == external_header);
    ok(18, cp->Data.HdrContent[HDR__ORGANIZATION].Value
               == original_input.data + original_input.used);
    cp->Data.HdrContent[HDR__ORGANIZATION].Value = NULL;
    free(original_input.data);
    original_input.data = NULL;
    SCHANwakeup(&Now);
}

/* Exercise NCproc through its normal reader.  Eight consumed bytes precede
   a retained partial article smaller than the movement threshold. */
static void
test_compaction(void)
{
    static char generated[] = "generated";
    CHANNEL *cp;
    char *end;
    int fds[2];

    if (pipe(fds) < 0)
        sysdie("cannot create pipe");
    cp = NCcreate(fds[0], false, true);
    cp->State = CSgetbody;
    memcpy(cp->In.data, "consumedbody", 12);
    cp->In.used = 12;
    cp->Start = 8;
    cp->Next = cp->In.used;
    cp->Data.CurHeader = cp->Data.Body = cp->Start;
    cp->Data.HdrContent[HDR__SUBJECT].Value = cp->In.data + cp->Start;
    cp->Data.HdrContent[HDR__KEYWORDS].Value = generated;
    end = cp->In.data + cp->In.used + 1;
    cp->Data.BytesHeader = end;
    cp->Data.HdrContent[HDR__ORGANIZATION].Value = end;
    innconf->datamovethreshold = 6;

    if (write(fds[1], "!", 1) != 1)
        sysdie("cannot write to pipe");
    cp->Reader(cp);
    ok(22, cp->Start == 0 && cp->Next == 5 && cp->In.used == 5);
    ok(23, memcmp(cp->In.data, "body!", 5) == 0);
    ok(24, cp->Data.CurHeader == 0 && cp->Data.Body == 0);
    ok(25, cp->Data.HdrContent[HDR__SUBJECT].Value == cp->In.data);
    ok(26, cp->Data.HdrContent[HDR__KEYWORDS].Value == generated);
    ok(27, cp->Data.BytesHeader == end);
    ok(28, cp->Data.HdrContent[HDR__ORGANIZATION].Value == end);

    close(fds[1]);
    cp->Reader(cp);
}

static void
send_input(CHANNEL *cp, int fd, const char *input)
{
    if (xwrite(fd, input, strlen(input)) < 0)
        sysdie("cannot send channel input");
    cp->Reader(cp);
}

/* Accepted-byte totals must not bypass the buffer movement threshold. */
static void
test_compaction_totals(void)
{
    CHANNEL *cp;
    int fds[2], i;
    unsigned long threshold = innconf->datamovethreshold;
    unsigned long maxartsize = innconf->maxartsize;

    innconf->datamovethreshold = 6;
    innconf->maxartsize = 1024;
    for (i = 0; i < 2; i++) {
        if (pipe(fds) < 0)
            sysdie("cannot create pipe");
        cp = NCcreate(fds[0], false, true);
        cp->State = CSgetbody;
        cp->Size = i == 0 ? 0 : 2048;
        memcpy(cp->In.data, "skipbody", 8);
        cp->In.used = 8;
        cp->Start = 4;
        cp->Next = cp->In.used;
        ARTprepare(cp);

        send_input(cp, fds[1], "!");
        ok(47 + 2 * i, cp->Start == 4 && cp->Next == 9 && cp->In.used == 9
                           && memcmp(cp->In.data, "skipbody!", 9) == 0);
        send_input(cp, fds[1], "!!");
        ok(48 + 2 * i, cp->Start == 0 && cp->Next == 7 && cp->In.used == 7
                           && memcmp(cp->In.data, "body!!!", 7) == 0);

        close(fds[1]);
        cp->Reader(cp);
    }
    innconf->datamovethreshold = threshold;
    innconf->maxartsize = maxartsize;
}

/* The stored size belongs only to the batch currently being received. */
static void
test_xbatch_size(void)
{
    CHANNEL *cp;
    int sockets[2];
    char *incoming = innconf->pathincoming;
    char no_spool[] = "/dev/null";

    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) < 0)
        sysdie("cannot create socket pair");
    cp = NCcreate(sockets[0], false, true);
    send_input(cp, sockets[1], "XBATCH 4\r\n");
    ok(29, cp->State == CSgetcmd && cp->XBatchSize == 0);
    cp->Xbatch = true;
    send_input(cp, sockets[1], "XBATCH -1\r\n");
    ok(30, cp->State == CSgetcmd && cp->XBatchSize == 0);
    send_input(cp, sockets[1], "XBATCH 4\r\n");
    ok(31, cp->State == CSgetxbatch && cp->XBatchSize == 4);
    /* Complete the transfer without creating a spool file. */
    innconf->pathincoming = no_spool;
    send_input(cp, sockets[1], "test");
    innconf->pathincoming = incoming;
    ok(32, cp->State == CSgetcmd && cp->XBatchSize == 0);
    send_input(cp, sockets[1], "XBATCH 2\r\n");
    ok(33, cp->State == CSgetxbatch && cp->XBatchSize == 2);
    CHANclose(cp, "xbatch");
    close(sockets[1]);
}

static int sleeper;
static int empty_pipe[2];

/* Leave a free channel on the sleep list.  CHANreadloop must close it
   during this pass, before dispatching the next reader. */
static void
free_reader(CHANNEL *cp)
{
    RCHANremove(cp);
    SCHANadd(cp, 0, NULL, NULL, NULL);
    cp->Type = CTfree;
}

/* Reuse both regular file descriptors for an empty pipe, keeping the
   same read interest.  A stale registration makes the pipe look like
   an always-readable regular file, even on systems without kqueue. */
__attribute__((__noreturn__)) static void
check_reuse(CHANNEL *cp)
{
    int fd = cp->fd;
    char spool[] = "output";
    SITE site = {0};
    fd_set reads, writes;
    struct timeval timeout = {0, 0};

    if (fcntl(sleeper, F_GETFD) != -1 || errno != EBADF)
        die("sleeping channel still open");
    if (dup2(empty_pipe[0], sleeper) < 0)
        sysdie("cannot reuse sleeping channel");

    /* A write to the read-only file forces SITEflush to spool the data. */
    site.Name = "test";
    site.Type = FTchannel;
    site.SpoolName = spool;
    site.Channel = cp;
    WCHANset(cp, "!", 1);
    SITEflush(&site, false);
    if (site.Channel != NULL || cp->Out.left != 0 || fcntl(fd, F_GETFD) != -1
        || errno != EBADF)
        die("cannot spool channel");
    if (dup2(empty_pipe[0], fd) < 0)
        sysdie("cannot reuse spooled channel");

    FD_ZERO(&reads);
    FD_SET(sleeper, &reads);
    FD_SET(fd, &reads);
    FD_ZERO(&writes);
    if (feed_wait(fd + 1, &reads, &writes, NULL, &timeout) < 0)
        sysdie("cannot check pipe readiness");
    ok(52, !FD_ISSET(sleeper, &reads));
    ok(53, !FD_ISSET(fd, &reads));
    feed_forget(sleeper);
    feed_forget(fd);
    close(sleeper);
    close(fd);
    close(empty_pipe[0]);
    close(empty_pipe[1]);
    free(status_file);
    rmdir(innconf->pathlog);
    CHANshutdown();
    unlink("output");
    exit(0);
}

static void
wakeup(CHANNEL *cp)
{
    int fd;

    ok(19, true);
    ok_string(20, "some random text", cp->Argument);
    CHANclose(cp, CHANname(cp));
    ok_int(21, CTfree, cp->Type);
    test_compaction();
    test_xbatch_size();
    test_close_nntp();
    test_wip();
    ok(43, checkpoint_ok);
    ok(44, duration_ok);

    /* The reader ran at the first status deadline.  A wall clock step
       alone must not cause another report. */
    ok(45, unlink(status_file) == 0);
    Now.tv_sec += 3600;
    STATUSmainloophook();
    ok(46, unlink(status_file) < 0 && errno == ENOENT);
    test_compaction_totals();
    ok(51, flush_ok);

    /* Both readers are ready on the next pass, in descriptor order. */
    message_handlers_warn(0);
    if (pipe(empty_pipe) < 0 || (sleeper = open("output", O_RDONLY)) < 0
        || (fd = dup(sleeper)) < 0)
        sysdie("cannot prepare channels for reuse");
    RCHANadd(CHANcreate(sleeper, CTany, CSwaiting, free_reader, NULL));
    RCHANadd(CHANcreate(fd, CTany, CSwaiting, check_reuse, NULL));
}

/* ARTstore fills the header buffer of an NNTP channel when a feed uses the
   H item of the W flag.  Closing the channel must free it, as CHANcreate
   overwrites the channel when its slot is reused. */
static void
test_close_nntp(void)
{
    CHANNEL *cp;
    int fd;

    fd = open("/dev/null", O_RDONLY);
    if (fd < 0)
        sysdie("cannot open /dev/null");
    if (!isvalidfd(fd))
        sysdie("file descriptor %d too high (see rlimitnofile in inn.conf)",
               fd);
    cp = CHANcreate(fd, CTnntp, CSgetcmd, reader, NULL);
    buffer_set(&cp->Data.Headers, "Path: test\n", strlen("Path: test\n"));
    ok(34, cp->Data.Headers.data != NULL);
    SCHANadd(cp, 60, NULL, wakeup, NULL);
    Now.tv_sec -= 300;
    ok(35, CHANidle(cp) == 0 && cp->LastActive == Now.tv_sec + 300);
    ok(36, CHANwaketime(cp) == Now.tv_sec + 60);
    SCHANremove(cp);
    message_handlers_notice(1, record_duration);
    CHANclose(cp, "test nntp");
    message_handlers_notice(0);
    Now.tv_sec += 300;
    ok(37, cp->Data.Headers.data == NULL);
    ok(38, cp->Data.Headers.size == 0 && cp->Data.Headers.used == 0
               && cp->Data.Headers.left == 0);
}


/* Clock changes must neither release a new offer nor keep an old one
   reserved.  The same channel retains the reservation until expiry. */
static void
test_wip(void)
{
    const char *id = "<wip@example.com>";
    CHANNEL owner;
    CHANNEL peer;
    WIP *wp;

    memset(&owner, 0, sizeof(owner));
    memset(&peer, 0, sizeof(peer));
    WIPnew(id, &owner);
    Now.tv_sec += 3600;
    ok(39, WIPinprogress(id, &peer, true));
    WIPfree(WIPbyid(id));
    Now.tv_sec -= 3600;

    wp = WIPnew(id, &owner);
    wp->StartTick -= innconf->wipcheck;
    Now.tv_sec -= 3600;
    ok(40, !WIPinprogress(id, &peer, true) && WIPbyid(id)->Chan == &owner);
    wp->StartTick -= innconf->wipexpire - innconf->wipcheck + 1;
    ok(41, !WIPinprogress(id, &peer, true) && WIPbyid(id)->Chan == &peer);
    WIPfree(WIPbyid(id));
    Now.tv_sec += 3600;

    /* A transfer that began at elapsed second zero still extends the
       reservation by the channel's longest transfer time. */
    owner.ArtActive = true;
    owner.ArtBeg = 0;
    owner.ArtMax = innconf->wipexpire;
    wp = WIPnew(id, &owner);
    wp->StartTick -= innconf->wipcheck;
    ok(42, WIPinprogress(id, &peer, true));
    WIPfree(WIPbyid(id));
}
