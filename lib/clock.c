/* Elapsed time for deadlines. */

#include "portable/system.h"

#include <errno.h>

#include "portable/clock.h"

/* Count positive wall-clock intervals on systems without a monotonic
   clock.  After a backward step the next tick advances immediately. */
struct timeval
inn_deadline_now_r(struct inn_deadline_state *state)
{
    struct timeval now;
    int64_t sample;
    int oerrno = errno;
#ifdef HAVE_CLOCK_MONOTONIC
    struct timespec ts;

    if (!state->use_wall_clock && clock_gettime(CLOCK_MONOTONIC, &ts) == 0) {
        sample = (int64_t) ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
    } else
#endif
    {
#ifdef HAVE_CLOCK_MONOTONIC
        /* Never subtract readings from different clocks. */
        if (!state->use_wall_clock) {
            state->use_wall_clock = true;
            state->initialized = false;
        }
#endif
        gettimeofday(&now, NULL);
        sample = (int64_t) now.tv_sec * 1000000 + now.tv_usec;
    }
    if (state->initialized && sample > state->previous)
        state->elapsed += sample - state->previous;
    state->previous = sample;
    state->initialized = true;
    now.tv_sec = state->elapsed / 1000000;
    now.tv_usec = state->elapsed % 1000000;
    errno = oerrno;
    return now;
}

struct timeval
inn_deadline_now(void)
{
    static struct inn_deadline_state state;

    return inn_deadline_now_r(&state);
}
