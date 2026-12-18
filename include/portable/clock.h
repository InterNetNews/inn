/* Elapsed time for deadlines. */

#ifndef PORTABLE_CLOCK_H
#define PORTABLE_CLOCK_H

#include "portable/system.h"

#ifdef HAVE_SYS_TIME_H
#    include <sys/time.h>
#endif
#include <time.h>

BEGIN_DECLS

/* Zero-initialize one state per operation.  The first reading is zero.
   Compare only readings from the same state, never calendar timestamps. */
struct inn_deadline_state {
    int64_t previous; /* Last sample in microseconds. */
    int64_t elapsed;  /* Microseconds since the first reading. */
    bool initialized;
    bool use_wall_clock;
};

/* Reading the clock preserves errno. */
struct timeval inn_deadline_now_r(struct inn_deadline_state *state);

/* Set remaining to the time left in a finite timeout in seconds.  Return
   false if it has expired.  Start the timer on the first call. */
static inline bool
inn_deadline_remaining(struct inn_deadline_state *state, time_t timeout,
                       struct timeval *remaining)
{
    struct timeval now = inn_deadline_now_r(state);

    if (now.tv_sec >= timeout)
        return false;
    remaining->tv_sec = timeout - now.tv_sec;
    remaining->tv_usec = 0;
    if (now.tv_usec != 0) {
        remaining->tv_sec--;
        remaining->tv_usec = 1000000 - now.tv_usec;
    }
    return true;
}

/* Single-threaded callers sharing a common origin in this process. */
struct timeval inn_deadline_now(void);

/* Seconds and fractional seconds for elapsed-time statistics. */
static inline double
inn_deadline_seconds(void)
{
    struct timeval now = inn_deadline_now();

    return (double) now.tv_sec + (double) now.tv_usec / 1000000;
}

/* Split a nonnegative interval into seconds and microseconds for select. */
static inline struct timeval
inn_timeval_from_usec(int64_t usec)
{
    struct timeval tv;

    tv.tv_sec = usec / 1000000;
    tv.tv_usec = usec % 1000000;
    return tv;
}

/* Accumulate short intervals before rounding to milliseconds. */
static inline int64_t
inn_elapsed_usec(struct timeval start, struct timeval end)
{
    int64_t usec = (int64_t) (end.tv_sec - start.tv_sec) * 1000000;

    return usec + end.tv_usec - start.tv_usec;
}

static inline int64_t
inn_elapsed_msec(struct timeval start, struct timeval end)
{
    return inn_elapsed_usec(start, end) / 1000;
}

END_DECLS

#endif /* PORTABLE_CLOCK_H */
