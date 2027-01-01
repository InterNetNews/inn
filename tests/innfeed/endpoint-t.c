/* Exercise endpoint reads across prefilled buffers and timer deadlines. */

#define LIBTEST_NEW_FORMAT 1
#include "portable/system.h"
#include "portable/clock.h"

#include <errno.h>
#include <signal.h>
#ifdef HAVE_SYS_SELECT_H
#    include <sys/select.h>
#endif
#include <time.h>

#include "inn/innconf.h"
#include "inn/timer.h"
#include "tap/basic.h"

#include "../../innfeed/buffer.h"
#include "../../innfeed/configfile.h"
#include "../../innfeed/endpoint.h"
#include "../../innfeed/host.h"
#include "../../innfeed/innfeed.h"
#include "../../lib/feed.h"

static struct timeval elapsed;
static bool interrupt_wait;
static bool limit_wait;
static int signal_before_wait;
static int signal_errno;
static unsigned int signal_calls;

static int
test_select(int nfds, fd_set *r, fd_set *w, fd_set *e, struct timeval *tv)
{
    if (limit_wait) {
        struct timeval limit = {0, 100000};
        int result;

        /* Deliver the signal after Run has prepared its descriptor sets,
           immediately before entering the real wait. */
        if (signal_before_wait != 0) {
            errno = EDOM;
            if (raise(signal_before_wait) != 0)
                sysbail("cannot raise test signal");
            signal_errno = errno;
            signal_before_wait = 0;
        }
        result = feed_wait(nfds, r, w, e, &limit);
        if (result == 0)
            stopRun();
        return result;
    }
    if (interrupt_wait) {
        interrupt_wait = false;
        errno = EINTR;
        return -1;
    }
    return select(nfds, r, w, e, tv);
}

/* A profiling summary can change errno when it logs the results. */
#undef select
#define select                     test_select
#define TMRnow()                   2000UL
#define TMRsummary(prefix, labels) ((void) (labels), errno = EIO)

#define inn_deadline_now()         elapsed
#ifdef HAVE_LIBEVENT
#    define feed_wait test_select
#endif
#include "../../innfeed/endpoint.c"
#undef inn_deadline_now
#undef TMRsummary
#undef TMRnow
#undef feed_wait
#undef select

/* The event loop also services the feed configuration, logging and host
   statistics in the daemon. */
const char *InputFile = NULL;
scope *topScope = NULL;

void
gCalcHostBlStat(void)
{
}

int
getInteger(scope *s UNUSED, const char *name UNUSED, long *result UNUSED,
           int inherit UNUSED)
{
    return 0;
}

void
logOrPrint(int level UNUSED, FILE *fp UNUSED, const char *format UNUSED, ...)
{
}

void
d_printf(unsigned int level UNUSED, const char *format UNUSED, ...)
{
}

const char *
boolToString(bool flag)
{
    return flag ? "true" : "false";
}

struct read_expectation {
    const char *const *contents;
    size_t count;
};

struct write_data {
    const char *data;
    size_t length;
};

/* Work callbacks run after pending reads.  Closing the writer also lets an
   incomplete read finish with EOF and report the actual buffer contents. */
static void
send_rest(EndPoint writer, void *data)
{
    struct write_data *write_data = data;

    if (write(endPointFd(writer), write_data->data, write_data->length)
        != (ssize_t) write_data->length)
        sysbail("cannot finish writing to pipe");
    delEndPoint(writer);
}

static void
read_done(EndPoint reader UNUSED, IoStatus status, Buffer *buffers, void *data)
{
    const struct read_expectation *expected = data;
    size_t i;

    is_int(IoDone, status, "read completed");
    for (i = 0; i < expected->count; i++) {
        size_t length = strlen(expected->contents[i]);

        is_int(length, bufferDataSize(buffers[i]), "size of buffer %zu", i);
        is_blob(expected->contents[i], bufferBase(buffers[i]), length,
                "buffer %zu", i);
    }
    stopRun();
}

static void
run_read(Buffer *buffers, size_t count, const char *initial,
         const char *continuation, const char *const *expected)
{
    struct read_expectation read_data = {expected, count};
    struct write_data write_data = {continuation, strlen(continuation)};
    EndPoint reader, writer;
    size_t i;
    int fds[2];

    if (pipe(fds) < 0)
        sysbail("cannot create pipe");
    reader = newEndPoint(fds[0]);
    writer = newEndPoint(fds[1]);
    if (reader == NULL || writer == NULL)
        bail("cannot create endpoints");
    if (!prepareRead(reader, buffers, read_done, &read_data, 0))
        bail("cannot schedule read");
    if (write(endPointFd(writer), initial, strlen(initial))
        != (ssize_t) strlen(initial))
        sysbail("cannot start writing to pipe");
    addWorkCallback(writer, send_rest, &write_data);
    Run();

    delEndPoint(reader);
    for (i = 0; i < count; i++)
        delBuffer(buffers[i]);
}

static void
stop_timer(TimeoutId id UNUSED, void *data UNUSED)
{
    stopRun();
}

/* Record the elapsed time at which a timer fires. */
static void
record_timer(TimeoutId id UNUSED, void *data)
{
    *(time_t *) data = elapsed.tv_sec;
}

/* Take ten seconds and reschedule, as a reconnect may. */
static void
slow_timer(TimeoutId id UNUSED, void *data)
{
    elapsed.tv_sec += 10;
    *(TimeoutId *) data = prepareSleep(NULL, 30, NULL);
}

/* Queue an absolute wake before a wall clock step and a relative retry
   after it.  Both should fire at the same elapsed deadline. */
static void
check_timers(int step)
{
    time_t wake = 0, retry = 0;
    TimeoutId wake_id, retry_id;

    elapsed.tv_sec = 10000;
    PrivateTime = 11000;
    wake_id = prepareWake(record_timer, theTime() + 600, &wake);
    PrivateTime += step;
    retry_id = prepareSleep(record_timer, 600, &retry);

    /* Stop at each sample independently of the two scheduling functions. */
    elapsed.tv_sec = 10599;
    timerElemAdd(elapsed.tv_sec, stop_timer, NULL);
    Run();
    is_int(0, wake, "wake pending after a %+d second step", step);
    is_int(0, retry, "retry pending after a %+d second step", step);
    elapsed.tv_sec = 10600;
    timerElemAdd(elapsed.tv_sec, stop_timer, NULL);
    Run();
    is_int(10600, wake, "wake fires at its deadline after a %+d second step",
           step);
    is_int(10600, retry, "retry fires at its deadline after a %+d second step",
           step);
    removeTimeout(wake_id);
    removeTimeout(retry_id);
}

/* No descriptor or timer should need to wake a pending signal. */
static void
record_signal(int signum UNUSED)
{
    signal_calls++;
    stopRun();
}

static void
check_signal(int signum, bool before_wait)
{
    TimeoutId timeout;

    setSigHandler(signum, record_signal);
    signal_calls = 0;
    timeout = prepareSleep(stop_timer, 3600, NULL);
    if (before_wait)
        signal_before_wait = signum;
    else {
        errno = EDOM;
        if (raise(signum) != 0)
            sysbail("cannot raise test signal");
        signal_errno = errno;
    }
    limit_wait = true;
    Run();
    limit_wait = false;
    is_int(1, signal_calls, "signal %d delivered %s is handled without I/O",
           signum, before_wait ? "just before select" : "before Run");
    is_int(EDOM, signal_errno, "signal handler preserves errno");
    removeTimeout(timeout);
    setSigHandler(signum, SIG_IGN);
}

/* A full notification pipe must not block an asynchronous handler. */
static void
check_full_signal_pipe(void)
{
    char bytes[4096] = {0};
    ssize_t written;
    TimeoutId timeout;

    setSigHandler(SIGTERM, record_signal);
    do {
        written = write(signalPipe[1], bytes, sizeof(bytes));
    } while (written > 0 || (written < 0 && errno == EINTR));
    /* Fill any space too small for another atomic write of the buffer. */
    do {
        written = write(signalPipe[1], bytes, 1);
    } while (written > 0 || (written < 0 && errno == EINTR));
    ok(written < 0 && errno == EAGAIN,
       "signal pipe can fill without blocking");

    errno = EDOM;
    if (raise(SIGTERM) != 0)
        sysbail("cannot raise test signal");
    is_int(EDOM, errno, "full signal pipe preserves errno");
    signal_calls = 0;
    timeout = prepareSleep(stop_timer, 3600, NULL);
    limit_wait = true;
    Run();
    limit_wait = false;
    is_int(1, signal_calls, "full pipe still dispatches the pending signal");
    removeTimeout(timeout);
    setSigHandler(SIGTERM, SIG_IGN);
}

int
main(void)
{
    static const char *const one_expected[] = {"A1234567"};
    static const char *const partial_expected[] = {"A1234", "B5678", "C9abc"};
    static const char *const full_expected[] = {"ABCDE", "B1234", "C5678"};
    static const char *const full_only_expected[] = {"ABCDE"};
    Buffer buffers[4] = {NULL};
    struct innconf config = {0};
    struct timeval timeout;
    TimeoutId next = 0;
    size_t i, n;

    plan(40);
    alarm(30);
    innconf = &config;
    setSigHandler(SIGHUP, SIG_IGN);

    /* Resume a short read into one buffer. */
    buffers[0] = newBuffer(8);
    memcpy(bufferBase(buffers[0]), "A", 1);
    bufferSetDataSize(buffers[0], 1);
    run_read(buffers, 1, "12", "34567", one_expected);

    /* Cross buffer boundaries in both reads with preexisting data. */
    for (i = 0; i < 3; i++) {
        buffers[i] = newBuffer(5);
        memcpy(bufferBase(buffers[i]), &"ABC"[i], 1);
        bufferSetDataSize(buffers[i], 1);
    }
    run_read(buffers, 3, "12345", "6789abc", partial_expected);

    /* Start after a full first buffer when later buffers have space. */
    buffers[0] = newBuffer(5);
    memcpy(bufferBase(buffers[0]), "ABCDE", 5);
    bufferSetDataSize(buffers[0], 5);
    for (i = 1; i < 3; i++) {
        buffers[i] = newBuffer(5);
        memcpy(bufferBase(buffers[i]), &"ABC"[i], 1);
        bufferSetDataSize(buffers[i], 1);
    }
    run_read(buffers, 3, "12345", "6789abc", full_expected);

    /* A list containing only a full buffer completes without calling readv. */
    buffers[0] = newBuffer(5);
    memcpy(bufferBase(buffers[0]), "ABCDE", 5);
    bufferSetDataSize(buffers[0], 5);
    run_read(buffers, 1, "x", "", full_only_expected);

    check_timers(3600);
    check_timers(-3600);

    /* The time an overdue callback takes counts once in the next wait. */
    elapsed.tv_sec = 20000;
    prepareSleep(slow_timer, 0, &next);
    elapsed.tv_sec = 20001;
    ok(getTimeout(&timeout) == &timeout && timeout.tv_sec == 30,
       "next wait measured from after a slow callback");
    removeTimeout(next);

    /* The interrupted select must leave the immediate timer pending
       for the next pass through the event loop. */
    config.timer = 1;
    interrupt_wait = true;
    next = prepareSleep(stop_timer, 0, NULL);
    Run();
    ok(!removeTimeout(next), "profiling cannot hide an interrupted wait");

    /* Connections closed and opened again from timers, with no descriptor
       ready, leave one hole in the priority list each, which only the event
       loop removes.  Reusing the same descriptor every time, the list must
       still have room for every endpoint created. */
    n = maxEndPoints + 1;
    for (i = 0; i < n; i++) {
        int fd = open("/dev/null", O_RDONLY);
        EndPoint ep;

        if (fd < 0)
            sysbail("cannot open /dev/null");
        ep = newEndPoint(fd);
        if (ep == NULL)
            bail("cannot create endpoint %zu", i);
        if (priorityCount > maxEndPoints)
            break;
        delEndPoint(ep);
    }
    is_int(n, i, "priority list grows past its first size without the loop");

    check_signal(SIGHUP, false);
    check_signal(SIGHUP, true);
    check_signal(SIGTERM, true);
    check_full_signal_pipe();

    innconf = NULL;
    return 0;
}
