/* Test the accept loop shared by both nnrpd daemon modes. */

#include "portable/system.h"
#include "inn/macros.h"
#include "portable/socket.h"
#include <syslog.h>
#include <time.h>

#define LIBTEST_NEW_FORMAT 1
#include "tap/basic.h"

static long slept_ms;
static int failure;

static int
try_accept(int fd, struct sockaddr *addr UNUSED, socklen_t *len UNUSED)
{
    if (failure == 0)
        return fd;
    errno = failure;
    failure = 0;
    return -1;
}

/* Interrupt the first sleep after a quarter second. */
static int
record_sleep(const struct timespec *requested, struct timespec *remaining)
{
    long ms = requested->tv_sec * 1000 + requested->tv_nsec / 1000000;

    if (slept_ms == 0 && ms == 1000) {
        slept_ms = 250;
        remaining->tv_sec = 0;
        remaining->tv_nsec = 750000000;
        errno = EINTR;
        return -1;
    }
    slept_ms += ms;
    return 0;
}

static void
ignore_log(int priority UNUSED, const char *format UNUSED, ...)
{
}

int nnrpd_main(int, char **);
#undef accept
#undef syslog
#define accept    try_accept
#define nanosleep record_sleep
#define syslog    ignore_log
#define main      nnrpd_main
#include "../../nnrpd/nnrpd.c"
#undef main
#undef syslog
#undef nanosleep
#undef accept

int
main(void)
{
    static const int errors[] = {EAGAIN, EMFILE, ENFILE, ENOBUFS, ENOMEM};
    int fds[2];
    fd_set ready;
    size_t i;

    plan(ARRAY_SIZE(errors) + 1);
    alarm(10);
    errno = EMFILE;
    WaitChild(SIGCHLD);
    is_int(EMFILE, errno, "reaping children preserves the accept error");

    /* EOF keeps the descriptor readable across the failed accept. */
    if (pipe(fds) < 0)
        sysbail("pipe");
    close(fds[1]);
    FD_ZERO(&ready);
    FD_SET(fds[0], &ready);
    for (i = 0; i < ARRAY_SIZE(errors); i++) {
        int fd;

        failure = errors[i];
        slept_ms = 0;
        fd = AcceptConnection(fds, 1, &ready, fds[0]);
        ok(fd == fds[0] && slept_ms == (errors[i] == EAGAIN ? 0 : 1000),
           "retry delay after %s", strerror(errors[i]));
    }
    close(fds[0]);
    return 0;
}
