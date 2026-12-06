/* Exercise a single endpoint read resumed across prefilled buffers. */

#define LIBTEST_NEW_FORMAT 1
#include "portable/system.h"

#include <signal.h>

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

/* Work callbacks run after pending reads.  Closing the writer also lets an
   incomplete read finish with EOF and report the actual buffer contents. */
static void
send_rest(EndPoint writer, void *data UNUSED)
{
    if (write(endPointFd(writer), "6789abc", 7) != 7)
        sysbail("cannot finish writing to pipe");
    delEndPoint(writer);
}

static void
read_done(EndPoint reader UNUSED, IoStatus status, Buffer *buffers,
          void *data UNUSED)
{
    static const char *const expected[] = {"A1234", "B5678", "C9abc"};
    size_t i;

    is_int(IoDone, status, "read completed");
    for (i = 0; i < ARRAY_SIZE(expected); i++) {
        is_int(5, bufferDataSize(buffers[i]), "size of buffer %zu", i);
        is_blob(expected[i], bufferBase(buffers[i]), 5, "buffer %zu", i);
    }
    stopRun();
}

int
main(void)
{
    Buffer buffers[4] = {NULL};
    EndPoint reader, writer;
    struct innconf config = {0};
    size_t i;
    int fds[2];

    plan(7);
    alarm(30);
    innconf = &config;
    if (pipe(fds) < 0)
        sysbail("cannot create pipe");
    reader = newEndPoint(fds[0]);
    writer = newEndPoint(fds[1]);
    if (reader == NULL || writer == NULL)
        bail("cannot create endpoints");
    for (i = 0; i < 3; i++) {
        buffers[i] = newBuffer(5);
        memcpy(bufferBase(buffers[i]), &"ABC"[i], 1);
        bufferSetDataSize(buffers[i], 1);
    }
    if (!prepareRead(reader, buffers, read_done, NULL, 0))
        bail("cannot schedule read");
    if (write(endPointFd(writer), "12345", 5) != 5)
        sysbail("cannot start writing to pipe");
    addWorkCallback(writer, send_rest, NULL);
    setSigHandler(SIGHUP, SIG_IGN);
    Run();

    delEndPoint(reader);
    for (i = 0; i < 3; i++)
        delBuffer(buffers[i]);
    innconf = NULL;
    return 0;
}
