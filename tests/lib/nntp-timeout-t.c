/* An interrupted wait must not restart an NNTP read timeout. */

#include "portable/system.h"

#define inn_deadline_now   test_deadline_now
#define inn_deadline_now_r test_deadline_now_r
#include "portable/clock.h"
#include "portable/socket.h"
#ifdef HAVE_SYS_SELECT_H
#    include <sys/select.h>
#endif

#define LIBTEST_NEW_FORMAT 1
#include "tap/basic.h"

static struct timeval tick;
static unsigned int calls;
static bool blocking, reduced, unlimited, renewed;
static int writer = -1;

static int
test_select(int nfds UNUSED, fd_set *reads UNUSED, fd_set *writes UNUSED,
            fd_set *except UNUSED, struct timeval *tv)
{
    calls++;
    if (unlimited) {
        blocking = tv == NULL;
        return 1;
    }
    if (calls == 1) {
        tick.tv_sec++;
        tick.tv_usec = 250000;
        if (writer >= 0)
            return 1;
        socket_set_errno(EINTR);
        return -1;
    }
    if (writer >= 0) {
        renewed = tv != NULL && tv->tv_sec == 1 && tv->tv_usec == 0;
        if (write(writer, "ready\r\n", 7) != 7)
            sysbail("write");
        return 1;
    }
    reduced = tv != NULL && tv->tv_sec == 0 && tv->tv_usec == 250000;
    return 0;
}

/* Drive the real per-operation clock across a second boundary. */
#ifdef HAVE_CLOCK_MONOTONIC
static int
read_ticks(clockid_t id, struct timespec *ts)
{
    if (id != CLOCK_MONOTONIC)
        bail("clock_gettime called without CLOCK_MONOTONIC");
    ts->tv_sec = tick.tv_sec;
    ts->tv_nsec = tick.tv_usec * 1000;
    return 0;
}

#    undef clock_gettime
#    define clock_gettime(id, ts) read_ticks((id), (ts))
#endif
#undef gettimeofday
#define gettimeofday(tv, tz) (*(tv) = tick)
#include "../../lib/clock.c"
#undef gettimeofday
#undef clock_gettime

#undef select
#define select test_select
#include "../../lib/nntp.c"
#undef select
#undef inn_deadline_now_r
#undef inn_deadline_now

int
main(void)
{
    struct nntp *nntp;
    enum nntp_status status;
    char *line;
    int fds[2];

    plan(4);
    alarm(10);

    if (pipe(fds) < 0)
        sysbail("pipe");
    tick.tv_sec = 10;
    tick.tv_usec = 500000;
    nntp = nntp_new(fds[0], -1, 0, 1);
    status = nntp_read_line(nntp, &line);
    ok(status == NNTP_READ_TIMEOUT && calls == 2 && reduced,
       "NNTP read keeps its deadline across signals");

    /* The first four bytes arrive after 750 ms.  The wait for the rest
       of the same line should get the full second again. */
    calls = 0;
    tick.tv_usec = 500000;
    writer = fds[1];
    if (write(writer, "200 ", 4) != 4)
        sysbail("write");
    status = nntp_read_line(nntp, &line);
    ok(status == NNTP_READ_OK && calls == 2 && renewed
           && strcmp(line, "200 ready") == 0,
       "a partial line starts a new wait for more data");
    writer = -1;

    if (write(fds[1], "200 ready\r\n", 11) != 11)
        sysbail("write");
    calls = 0;
    unlimited = true;
    nntp_timeout(nntp, 0);
    status = nntp_read_line(nntp, &line);
    ok(status == NNTP_READ_OK && blocking && strcmp(line, "200 ready") == 0,
       "zero NNTP timeout waits forever");
    calls = 0;
    nntp->in_fd = FD_SETSIZE;
    status = nntp_read_line(nntp, &line);
    ok(status == NNTP_READ_ERROR && errno == EMFILE && calls == 0,
       "even an unlimited read checks the descriptor before select");
    nntp->in_fd = fds[0];
    nntp_free(nntp);
    close(fds[1]);
    return 0;
}
