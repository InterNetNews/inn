/* Exercise a single endpoint read resumed across prefilled buffers. */

#define LIBTEST_NEW_FORMAT 1
#include "portable/system.h"

#include <signal.h>
#include <time.h>

#include "inn/innconf.h"
#include "tap/basic.h"

#include "../../innfeed/buffer.h"
#include "../../innfeed/configfile.h"
#include "../../innfeed/endpoint.h"
#include "../../innfeed/host.h"
#include "../../innfeed/innfeed.h"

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

int
main(void)
{
    static const char *const one_expected[] = {"A1234567"};
    static const char *const partial_expected[] = {"A1234", "B5678", "C9abc"};
    static const char *const full_expected[] = {"ABCDE", "B1234", "C5678"};
    static const char *const full_only_expected[] = {"ABCDE"};
    Buffer buffers[4] = {NULL};
    struct innconf config = {0};
    TimeoutId later;
    size_t i;

    plan(21);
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

    /* Moving the cached wall clock forward must not bring a pending
       retry ahead of a wakeup scheduled for right now. */
    PrivateTime = 10000;
    later = prepareSleep(NULL, 600, NULL);
    PrivateTime += 3600;
    prepareWake(stop_timer, theTime(), NULL);
    Run();
    ok(removeTimeout(later), "clock step leaves the retry pending");

    innconf = NULL;
    return 0;
}
