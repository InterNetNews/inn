/* An interrupted wait or short read must not restart a network timeout. */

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
static bool partial, reduced;

static int
interrupt_wait(int nfds UNUSED, fd_set *reads, fd_set *writes,
               fd_set *except UNUSED, struct timeval *tv)
{
    calls++;
    if (calls == 1) {
        tick.tv_sec++;
        tick.tv_usec = 250000;
        if (partial)
            return 1;
    } else if (calls == 2) {
        reduced = tv != NULL && tv->tv_sec == 0 && tv->tv_usec == 250000;
        tick.tv_usec = 500000;
    } else {
        /* Bound the test if the timeout erroneously starts over. */
        if (reads != NULL)
            FD_ZERO(reads);
        if (writes != NULL)
            FD_ZERO(writes);
        return 0;
    }
    socket_set_errno(EINTR);
    return -1;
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
#include "../../../lib/clock.c"
#undef gettimeofday
#undef clock_gettime

#undef select
#define select interrupt_wait
#include "../../../lib/network-innbind.c"
#include "../../../lib/network.c"
#undef select
#undef inn_deadline_now_r
#undef inn_deadline_now

static void
restart(void)
{
    calls = 0;
    reduced = false;
    tick.tv_sec = 10;
    tick.tv_usec = 500000;
}

int
main(void)
{
    int fds[2];
    char buf[2] = {0};
    bool failed;

    plan(5);
    alarm(10);
    if (pipe(fds) < 0)
        sysbail("pipe");

    restart();
    failed = connect_wait(fds[1], 1) == -1;
    ok(failed && socket_errno == ETIMEDOUT && calls == 2 && reduced,
       "connect keeps its deadline across signals");
    restart();
    failed = !nntp_connect_wait(fds[1], 1);
    ok(failed && socket_errno == ETIMEDOUT && calls == 2 && reduced,
       "NNTP connect keeps its deadline across signals");
    restart();
    failed = !network_write(fds[1], buf, sizeof(buf), 1);
    ok(failed && socket_errno == ETIMEDOUT && calls == 2 && reduced,
       "write keeps its deadline across signals");
    restart();
    failed = !network_read(fds[0], buf, sizeof(buf), 1);
    ok(failed && socket_errno == ETIMEDOUT && calls == 2 && reduced,
       "read keeps its deadline across signals");

    if (write(fds[1], "x", 1) != 1)
        sysbail("write");
    restart();
    partial = true;
    failed = !network_read(fds[0], buf, sizeof(buf), 1);
    ok(failed && socket_errno == ETIMEDOUT && calls == 2 && reduced
           && buf[0] == 'x',
       "partial read leaves only the remaining fraction of a second");
    close(fds[0]);
    close(fds[1]);
    return 0;
}
