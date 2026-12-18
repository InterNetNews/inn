/* Exercise both nnrpd output paths with a simulated interrupted wait. */

#include "portable/system.h"
#include "portable/clock.h"

#include <errno.h>
#include <sys/uio.h>

#include "inn/xwrite.h"
#define LIBTEST_NEW_FORMAT 1
#include "tap/basic.h"

static struct timeval tick;
static unsigned int waits, writes;
static char output[256];
static size_t used;
static long second_write;

static ssize_t
record_write(int fd UNUSED, const struct iovec *vec, int count)
{
    size_t start = used;
    int i;

    if (++writes == 2)
        second_write = tick.tv_sec * 1000000 + tick.tv_usec;
    for (i = 0; i < count; i++) {
        if (vec[i].iov_len > sizeof(output) - used)
            bail("too much output");
        memcpy(output + used, vec[i].iov_base, vec[i].iov_len);
        used += vec[i].iov_len;
    }
    return used - start;
}

static int
record_wait(int nfds UNUSED, fd_set *r UNUSED, fd_set *w UNUSED,
            fd_set *e UNUSED, struct timeval *tv)
{
    waits++;
    if (waits == 1) {
        tick.tv_usec = 250000;
        tv->tv_sec = tv->tv_usec = 0;
        errno = EINTR;
        return -1;
    }
    tick.tv_sec += tv->tv_sec;
    tick.tv_usec += tv->tv_usec;
    if (tick.tv_usec >= 1000000) {
        tick.tv_sec++;
        tick.tv_usec -= 1000000;
    }
    return 0;
}

#undef main
#undef select
#define select             record_wait
#define xwritev            record_write
#define inn_deadline_now() tick
#include "../../nnrpd/article.c"
#undef inn_deadline_now
#undef xwritev
#undef select

static void
check_rate(bool buffered)
{
    const char *path = buffered ? "buffered" : "vectored";
    char input[256];

    memset(input, 'a', 128);
    memset(input + 128, 'b', 128);
    tick = (struct timeval) {0, 0};
    used = writes = waits = 0;
    second_write = 0;
    MaxBytesPerSecond = 128;
    if (buffered) {
        SendIOb(input, sizeof(input));
        PushIOb();
    } else {
        SendIOv(input, sizeof(input));
        PushIOv();
    }
    ok(used == sizeof(input) && memcmp(output, input, used) == 0,
       "%s output preserves all bytes", path);
    is_int(2, writes, "%s output is split at the rate limit", path);
    is_int(1000000, second_write, "%s wait resumes after EINTR", path);
    ok(waits == 3 && tick.tv_sec == 2 && tick.tv_usec == 0,
       "%s wait includes both chunks", path);
}

int
main(void)
{
    plan(8);
    alarm(10);
    message_handlers_warn(0);
    check_rate(false);
    check_rate(true);
    free(_IO_buffer_);
    return 0;
}
