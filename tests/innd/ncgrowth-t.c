/* Tests for innd channel input growth: a streaming peer sends small TAKETHIS
   articles that are rejected while parsing, and every read ends inside the
   next article.  The consumed input must be reclaimed so that the buffer
   stays bounded.  Drives NCreader and NCproc through a socket pair, like
   test_xbatch_size in chan-t.c. */

#define LIBTEST_NEW_FORMAT 1

#include "portable/system.h"

#include <poll.h>
#include <sys/socket.h>
#ifdef HAVE_SYS_TIME_H
#    include <sys/time.h>
#endif
#include <time.h>

#include "inn/buffer.h"
#include "inn/fdflag.h"
#include "inn/innconf.h"
#include "inn/libinn.h"
#include "innperl.h"
#include "tap/basic.h"

#include "../../innd/innd.h"
#include "fakeinnd.h"

#define UNIT_SIZE 648
#define CMD_SIZE  30 /* "TAKETHIS <nnnnnnn@feed.test>\r\n" */

static unsigned long replies, bad_replies;
static char reply_line[256];
static size_t reply_len;
static unsigned long next_reply_id;

static void
initialize(void)
{
#if DO_PERL
    char empty_filter[] = "/dev/null";
#endif

    if (access("../data/etc/inn.conf", F_OK) < 0)
        if (access("data/etc/inn.conf", F_OK) == 0)
            if (chdir("innd") != 0)
                sysbail("cannot cd to innd");
    if (!innconf_read("../data/etc/inn.conf"))
        exit(1);
    Log = fopen("/dev/null", "w");
    if (Log == NULL)
        sysbail("cannot open /dev/null");
    CHANsetup(test_channel_limit(32));
    gettimeofday(&Now, NULL);
#if DO_PERL
    /* NCtakethis checks the message-ID filter before parsing the article. */
    PERLsetup(NULL, empty_filter, "filter_art");
#endif
}

/* One TAKETHIS command plus an article that is rejected during parsing
   ("Junk" has no colon-space) and has no Message-ID header field, so no
   history access happens. */
static void
make_unit(char *unit, unsigned long id)
{
    char *p = unit;
    int i;

    snprintf(p, CMD_SIZE + 1, "TAKETHIS <%07lu@feed.test>\r\n", id);
    p += CMD_SIZE;
    memcpy(p, "Junk\r\n\r\n", 8);
    p += 8;
    for (i = 0; i < 9; i++) {
        memset(p, 'x', 62);
        p[62] = '\r';
        p[63] = '\n';
        p += 64;
    }
    memset(p, 'x', 29);
    p += 29;
    memcpy(p, "\r\n.\r\n", 5);
    p += 5;
    if (p - unit != UNIT_SIZE)
        bail("unit size %ld", (long) (p - unit));
}

static void
drain(int fd)
{
    char buf[8192], want[64];
    ssize_t n, k;

    while ((n = read(fd, buf, sizeof(buf))) > 0) {
        for (k = 0; k < n; k++) {
            if (reply_len < sizeof(reply_line) - 1)
                reply_line[reply_len++] = buf[k];
            if (buf[k] != '\n')
                continue;
            reply_line[reply_len] = '\0';
            snprintf(want, sizeof(want), "439 <%07lu@feed.test>\r\n",
                     next_reply_id);
            if (strcmp(reply_line, want) != 0) {
                if (bad_replies < 3)
                    diag("unexpected reply \"%s\"", reply_line);
                bad_replies++;
            }
            next_reply_id++;
            replies++;
            reply_len = 0;
        }
    }
}

static void
feed(CHANNEL *cp, int peer, const char *data, size_t len)
{
    struct pollfd pfd;

    if (xwrite(peer, data, len) < 0)
        sysbail("cannot send channel input");
    pfd.fd = cp->fd;
    pfd.events = POLLIN;
    while (poll(&pfd, 1, 0) > 0 && (pfd.revents & POLLIN))
        cp->Reader(cp);
    drain(peer);
}

/* Send articles 0..max, each read but the first ending split bytes into the
   next unit.  Report and check the channel at each checkpoint. */
static void
run(size_t split, const unsigned long *checkpoints, size_t ncheck)
{
    CHANNEL *cp;
    int sockets[2];
    char cur[UNIT_SIZE], nxt[UNIT_SIZE], chunk[2 * UNIT_SIZE];
    unsigned long done, max = checkpoints[ncheck - 1];
    size_t c = 0, bound, kept;

    replies = bad_replies = 0;
    reply_len = 0;
    next_reply_id = 0;
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) < 0)
        sysbail("cannot create socket pair");
    if (!fdflag_nonblocking(sockets[1], true))
        sysbail("cannot set socket nonblocking");
    cp = NCcreate(sockets[0], false, true);
    cp->Streaming = true;

    /* Steady-state bound for a fixed buffer: consumed prefix and retained
       partial article both stay at or below the threshold. */
    bound = 4 * (innconf->datamovethreshold + START_BUFF_SIZE);

    make_unit(cur, 0);
    make_unit(nxt, 1);
    memcpy(chunk, cur, UNIT_SIZE);
    memcpy(chunk + UNIT_SIZE, nxt, split);
    feed(cp, sockets[1], chunk, UNIT_SIZE + split);
    for (done = 1;; done++) {
        if (done == checkpoints[c]) {
            diag("split=%lu N=%lu In.size=%lu Start=%lu Next=%lu In.used=%lu "
                 "replies=%lu state=%d threshold=%lu",
                 (unsigned long) split, done, (unsigned long) cp->In.size,
                 (unsigned long) cp->Start, (unsigned long) cp->Next,
                 (unsigned long) cp->In.used, replies, (int) cp->State,
                 innconf->datamovethreshold);
            ok(replies == done && bad_replies == 0,
               "split %lu N=%lu: %lu replies, all 439 for the right id",
               (unsigned long) split, done, done);
            /* What is retained must be exactly the start of article done
               (after its TAKETHIS line). */
            kept = cp->In.used - cp->Start;
            ok(split >= CMD_SIZE && kept == split - CMD_SIZE
                   && memcmp(cp->In.data + cp->Start, nxt + CMD_SIZE, kept)
                          == 0,
               "split %lu N=%lu: retained bytes are the partial article",
               (unsigned long) split, done);
            ok(cp->In.size <= bound, "split %lu N=%lu: In.size %lu <= %lu",
               (unsigned long) split, done, (unsigned long) cp->In.size,
               (unsigned long) bound);
            if (++c == ncheck)
                break;
        }
        memcpy(cur, nxt, UNIT_SIZE);
        make_unit(nxt, done + 1);
        memcpy(chunk, cur + split, UNIT_SIZE - split);
        memcpy(chunk + UNIT_SIZE - split, nxt, split);
        feed(cp, sockets[1], chunk, UNIT_SIZE);
    }
    /* Finish the last article; it must be rejected like the rest. */
    feed(cp, sockets[1], nxt + split, UNIT_SIZE - split);
    ok(replies == max + 1 && bad_replies == 0 && cp->State == CSgetcmd,
       "split %lu: final article rejected, back in command state",
       (unsigned long) split);
    CHANclose(cp, "growth");
    close(sockets[1]);
}

int
main(void)
{
    static const unsigned long counts[] = {200, 2000};

    plan(2 * (3 * 2 + 1));
    initialize();
    message_handlers_notice(0);
    alarm(60);

    /* A small threshold keeps the test fast; without reclaiming the consumed
       input, 200 articles already exceed the bound below several times. */
    innconf->datamovethreshold = 1024;

    /* Every read ends 320 bytes into the next unit (290 bytes into its
       article). */
    run(320, counts, 2);
    /* Every read ends right after the next TAKETHIS line, so the retained
       partial article is empty. */
    run(CMD_SIZE, counts, 2);
    CHANshutdown();
    return 0;
}
