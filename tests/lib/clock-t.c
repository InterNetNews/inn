/* Check deadline arithmetic with controlled clock readings. */

#include "portable/system.h"

#include <errno.h>
#ifdef HAVE_SYS_TIME_H
#    include <sys/time.h>
#endif
#include <time.h>

#define LIBTEST_NEW_FORMAT 1
#include "tap/basic.h"
#include "tap/float.h"

static struct timeval wall = {1000, 900000};

#ifdef HAVE_CLOCK_MONOTONIC
static struct timespec ticks = {42, 800000000};
static bool failed;

static int
read_ticks(clockid_t id, struct timespec *ts)
{
    if (id != CLOCK_MONOTONIC)
        bail("clock_gettime called without CLOCK_MONOTONIC");
    if (failed) {
        errno = EINVAL;
        return -1;
    }
    *ts = ticks;
    return 0;
}

#    undef clock_gettime
#    define clock_gettime(id, ts) read_ticks((id), (ts))
#endif

#undef gettimeofday
#define gettimeofday(tv, tz) (*(tv) = wall)
#define inn_deadline_now     test_deadline_now
#define inn_deadline_now_r   test_deadline_now_r
#include "../../lib/clock.c"

static void
check_time(long seconds, long microseconds, const char *message)
{
    struct timeval now = inn_deadline_now();

    ok(now.tv_sec == seconds && now.tv_usec == microseconds, "%s", message);
}

#ifdef HAVE_CLOCK_MONOTONIC
static void
initial_failure(void)
{
    struct inn_deadline_state state = {0};
    struct timeval now;

    failed = true;
    now = inn_deadline_now_r(&state);
    ok(now.tv_sec == 0 && now.tv_usec == 0,
       "first clock failure starts at zero");
    failed = false;
    wall.tv_sec++;
    now = inn_deadline_now_r(&state);
    ok(now.tv_sec == 1 && now.tv_usec == 0,
       "first clock failure selects the fallback");
}
#endif

/* Interleave two operations with different origins. */
static void
independent_clocks(void)
{
    struct inn_deadline_state first = {0}, second = {0};
    struct timeval now;

    wall.tv_sec = 100;
#ifdef HAVE_CLOCK_MONOTONIC
    failed = false;
    ticks.tv_sec = 10;
#endif
    now = inn_deadline_now_r(&first);
    ok(now.tv_sec == 0 && now.tv_usec == 0, "first operation starts at zero");
    wall.tv_sec++;
#ifdef HAVE_CLOCK_MONOTONIC
    ticks.tv_sec++;
#endif
    now = inn_deadline_now_r(&second);
    ok(now.tv_sec == 0 && now.tv_usec == 0, "second operation starts at zero");
    now = inn_deadline_now_r(&first);
    is_int(1, now.tv_sec,
           "starting a second operation leaves the first alone");
#ifdef HAVE_CLOCK_MONOTONIC
    failed = true;
    now = inn_deadline_now_r(&first);
    is_int(1, now.tv_sec, "first operation switches clocks without a jump");
    failed = false;
    ticks.tv_sec++;
    wall.tv_sec += 60;
#else
    wall.tv_sec++;
#endif
    now = inn_deadline_now_r(&second);
    is_int(1, now.tv_sec, "second operation keeps its own clock");
}

int
main(void)
{
    struct timeval waittime;

#ifdef HAVE_CLOCK_MONOTONIC
    struct timeval now;

    plan(25);
    initial_failure();
#else
    plan(21);
#endif
    ok(inn_elapsed_msec((struct timeval) {1, 999500},
                        (struct timeval) {2, 1000})
           == 1,
       "subtract before rounding to milliseconds");
    is_int(600,
           inn_elapsed_usec((struct timeval) {1, 999900},
                            (struct timeval) {2, 500}),
           "statistics retain sub-millisecond intervals");
    waittime = inn_timeval_from_usec(999999);
    ok(waittime.tv_sec == 0 && waittime.tv_usec == 999999,
       "a fractional delay stays in microseconds");
    waittime = inn_timeval_from_usec(1000000);
    ok(waittime.tv_sec == 1 && waittime.tv_usec == 0,
       "a full second is a valid select timeout");
    check_time(0, 0, "first reading sets the origin");
    check_time(0, 0, "identical readings leave the clock unchanged");
#ifdef HAVE_CLOCK_MONOTONIC
    wall.tv_sec -= 30;
    ticks.tv_sec++;
    check_time(1, 0, "wall clock changes do not affect the monotonic clock");
    failed = true;
    errno = EINTR;
    now = inn_deadline_now();
    ok(now.tv_sec == 1 && now.tv_usec == 0 && errno == EINTR,
       "changing clocks preserves elapsed time and errno");
    failed = false;
#else
    wall.tv_sec++;
    check_time(1, 0, "one second passes");
#endif
    wall.tv_sec -= 30;
    check_time(1, 0, "a backward step does not rewind the fallback clock");
    wall.tv_sec -= 60;
    check_time(1, 0, "a second backward step also leaves time unchanged");
    wall.tv_sec++;
    wall.tv_usec = 150000;
    check_time(1, 250000, "the fallback clock advances immediately");
    is_double(1.25, inn_deadline_seconds(), 1e-9,
              "statistics keep fractional seconds");
    wall.tv_usec = 900000;
    check_time(2, 0, "the fallback stays on the same clock");
    check_time(2, 0, "the fallback ignores a repeated reading");
    wall.tv_sec += 3600;
    check_time(3602, 0, "the fallback counts a forward clock step");

    if ((time_t) -1 > 0) {
        skip_block(3, "time_t cannot represent times before the epoch");
    } else {
        wall.tv_sec = -2;
        check_time(3602, 0, "a backward step can cross the epoch");
        wall.tv_sec++;
        check_time(3603, 0, "time advances before the epoch");
        wall.tv_sec = 0;
        check_time(3604, 0, "time advances across the epoch");
    }
    independent_clocks();
    return 0;
}
