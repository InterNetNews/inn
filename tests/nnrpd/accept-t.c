/* Test listener retries and broken pipe handling in nnrpd. */

#include "portable/system.h"
#include "inn/macros.h"
#include "portable/socket.h"
#include <syslog.h>
#include <time.h>

#define LIBTEST_NEW_FORMAT 1
#include "tap/basic.h"
#include "tap/process.h"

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

/* The handler must return before the normal write path shuts down. */
static void
broken_pipe(void *data UNUSED)
{
    struct innconf config = {0};
    int fds[2];

    alarm(5);
    innconf = &config;
    if (pipe(fds) < 0)
        sysbail("pipe");
    close(fds[0]);
    if (dup2(fds[1], STDIN_FILENO) < 0)
        sysbail("dup2");
    close(fds[1]);
    xsignal(SIGPIPE, CatchPipe);
    if (write(STDIN_FILENO, "x", 1) != -1 || errno != EPIPE)
        sysbail("expected EPIPE");
    puts("write returned");
    write_buffer("x", 1);
    puts("write loop continued");
}

int
main(void)
{
    static const int errors[] = {EAGAIN, EMFILE, ENFILE, ENOBUFS, ENOMEM};
    int fds[2];
    fd_set ready;
    size_t i;

    plan(ARRAY_SIZE(errors) + 4);
    alarm(10);
    is_function_output(broken_pipe, NULL, 0, "write returned\n",
                       "clean shutdown outside the SIGPIPE handler");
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
