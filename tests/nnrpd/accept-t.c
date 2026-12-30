/* Test accept filters, listener retries and broken pipe handling in nnrpd. */

#include "portable/system.h"
#include "inn/macros.h"
#include "portable/socket.h"
#include <syslog.h>
#include <time.h>

#define LIBTEST_NEW_FORMAT 1
#include "tap/basic.h"
#include "tap/messages.h"
#include "tap/process.h"

static long slept_ms;
static int failure;
static pid_t fork_result;
static int log_count;

static pid_t
try_fork(void)
{
    if (fork_result < 0)
        errno = EAGAIN;
    return fork_result;
}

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
record_log(int priority UNUSED, const char *format UNUSED, ...)
{
    log_count++;
}

#if defined(HAVE_OPENSSL) && defined(SO_ACCEPTFILTER)
/* Record the order of attempts without requiring any kernel modules. */
static char filters[32];
static int tls_error, data_error;

static int
try_filter(int fd, int level, int option, const void *value, socklen_t length)
{
    const struct accept_filter_arg *af = value;

    if (fd != 42 || level != SOL_SOCKET || option != SO_ACCEPTFILTER
        || length != sizeof(*af) || af->af_arg[0] != '\0')
        bail("unexpected accept filter arguments");
    if (filters[0] != '\0')
        strlcat(filters, " ", sizeof(filters));
    strlcat(filters, af->af_name, sizeof(filters));
    errno = strcmp(af->af_name, "tlsready") == 0 ? tls_error : data_error;
    return errno == 0 ? 0 : -1;
}

#    define setsockopt try_filter
#endif

#undef accept
#undef fork
#undef syslog
#define accept    try_accept
#define fork      try_fork
#define nanosleep record_sleep
#define syslog    record_log
#define main      nnrpd_main
#include "../../nnrpd/nnrpd.c"
#undef main
#undef syslog
#undef nanosleep
#undef fork
#undef accept
#undef setsockopt

#if defined(HAVE_OPENSSL) && defined(SO_ACCEPTFILTER)
static void
check_filter(enum accept_filter_mode mode, int tls, int data,
             const char *expected, const char *warning,
             const char *description)
{
    filters[0] = '\0';
    tls_error = tls;
    data_error = data;
    errors_capture();
    SetTLSAcceptFilter(42, mode);
    errors_uncapture();
    is_string(expected, filters, "%s (filters)", description);
    is_string(warning, errors, "%s (warning)", description);
    free(errors);
    errors = NULL;
}
#endif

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
    static const int failures[] = {EAGAIN, EMFILE, ENFILE, ENOBUFS, ENOMEM};
    static const char *const invalid[] = {
        "", "-1", "+1", " 1", "1x", "999999999999999999999999999999",
    };
    char count[32];
    int needed = 1;
    int fds[2];
    fd_set ready;
    size_t i;

    plan(ARRAY_SIZE(failures) + 4 + 16 + 9 + ARRAY_SIZE(invalid) + 4);
    alarm(10);
#if defined(HAVE_OPENSSL) && defined(SO_ACCEPTFILTER)
    check_filter(ACCF_OFF, 0, 0, "", NULL, "no filter by default");
    check_filter(ACCF_AUTO, 0, 0, "tlsready", NULL, "auto prefers tlsready");
    check_filter(ACCF_AUTO, ENOENT, 0, "tlsready dataready", NULL,
                 "auto falls back to dataready");
    check_filter(ACCF_AUTO, ENOENT, ENOENT, "tlsready dataready", NULL,
                 "auto tolerates missing filters");
    check_filter(ACCF_AUTO, EINVAL, 0, "tlsready",
                 "cannot install tlsready accept filter\n",
                 "auto stops on other failures");
    check_filter(ACCF_AUTO, ENOENT, EINVAL, "tlsready dataready",
                 "cannot install dataready accept filter\n",
                 "auto reports failures during fallback");
    check_filter(ACCF_TLS, ENOENT, 0, "tlsready",
                 "cannot install tlsready accept filter\n",
                 "explicit tlsready never falls back");
    check_filter(ACCF_DATA, 0, ENOENT, "dataready",
                 "cannot install dataready accept filter\n",
                 "explicit dataready skips tlsready");
#else
    skip_block(16, "requires OpenSSL and SO_ACCEPTFILTER");
#endif

    is_function_output(broken_pipe, NULL, 0, "write returned\n",
                       "clean shutdown outside the SIGPIPE handler");
    errno = EMFILE;
    WaitChild(SIGCHLD);
    is_int(EMFILE, errno, "reaping children preserves the accept error");

    is_int(0, inn_parse_count("0"), "zero selects fork on demand");
    is_int(12, inn_parse_count("012"), "prefork count is decimal");
    snprintf(count, sizeof(count), "%d", INT_MAX);
    is_int(INT_MAX, inn_parse_count(count), "largest prefork count");
    snprintf(count, sizeof(count), "%lu", (unsigned long) INT_MAX + 1);
    is_int(-1, inn_parse_count(count), "reject a count above INT_MAX");
    for (i = 0; i < ARRAY_SIZE(invalid); i++)
        is_int(-1, inn_parse_count(invalid[i]), "reject -P '%s'", invalid[i]);

    /* With -P 1, losing the last slot would leave no child to wait for. */
    fork_result = -1;
    log_count = 0;
    slept_ms = 0;
    is_int(-1, Prefork(&needed), "prefork fails");
    is_int(1, needed, "still need a child after a failed prefork");
    is_int(1, log_count, "log the prefork failure");
    is_int(1000, slept_ms, "wait a full second before retrying");
    fork_result = 42;
    is_int(42, Prefork(&needed), "prefork succeeds on retry");
    is_int(0, needed, "the new child fills the last slot");
    is_int(1000, slept_ms, "no delay on success");
    needed = 1;
    fork_result = 0;
    is_int(0, Prefork(&needed), "child can proceed to accept a connection");
    is_int(1, needed, "only the parent updates the count");

    /* EOF keeps the descriptor readable across the failed accept. */
    if (pipe(fds) < 0)
        sysbail("pipe");
    close(fds[1]);
    FD_ZERO(&ready);
    FD_SET(fds[0], &ready);
    for (i = 0; i < ARRAY_SIZE(failures); i++) {
        int fd;

        failure = failures[i];
        slept_ms = 0;
        fd = AcceptConnection(fds, 1, &ready, fds[0]);
        ok(fd == fds[0] && slept_ms == (failures[i] == EAGAIN ? 0 : 1000),
           "retry delay after %s", strerror(failures[i]));
    }
    close(fds[0]);
    return 0;
}
