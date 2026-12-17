/* Test suite for innfeed's handling of malformed peer responses. */

#define LIBTEST_NEW_FORMAT 1

#include "portable/system.h"

#include "portable/clock.h"
#include <sys/wait.h>

#include "inn/innconf.h"
#include "inn/libinn.h"
#include "inn/messages.h"
#include "inn/paths.h"
#include "tap/basic.h"

static struct timeval elapsed;
#define inn_deadline_now() elapsed
#include "../../innfeed/connection.c"
#undef inn_deadline_now

/*
 * Fakes for the Host, Article, EndPoint and config file code, so that the
 * response handling in connection.c can be driven without a peer.
 */
static int fakeHost;
static int fakeArticle;
static const char fakeMsgId[] = "<a@test.invalid>";
static unsigned int accepted, rejected, takenBack, notWanted, cxnDeadCalls;
static unsigned int noCrWarnings;
static long checkpointSeconds;
static bool writePending = true;

scope *topScope = NULL;
time_t PrivateTime = 0;

int
getInteger(scope *s UNUSED, const char *name UNUSED, long *rval UNUSED,
           int inherit UNUSED)
{
    return 0;
}

void
hostArticleAccepted(Host h UNUSED, Connection c UNUSED, Article a UNUSED)
{
    accepted++;
}

void
hostArticleDeferred(Host h UNUSED, Connection c UNUSED, Article a UNUSED)
{
}

void
hostArticleIsMissing(Host h UNUSED, Connection c UNUSED, Article a UNUSED)
{
}

void
hostArticleNotWanted(Host h UNUSED, Connection c UNUSED, Article a UNUSED)
{
    notWanted++;
}

void
hostArticleOffered(Host h UNUSED, Connection c UNUSED)
{
}

void
hostArticleRejected(Host h UNUSED, Connection c UNUSED, Article a UNUSED)
{
    rejected++;
}

const char *
hostBindAddr(Host h UNUSED)
{
    return NULL;
}

const char *
hostBindAddr6(Host h UNUSED)
{
    return NULL;
}

void
hostCxnBlocked(Host h UNUSED, Connection c UNUSED, char *reason UNUSED)
{
}

void
hostCxnDead(Host h UNUSED, Connection c UNUSED)
{
    cxnDeadCalls++;
}

bool
hostCxnGone(Host h UNUSED, Connection c UNUSED)
{
    return true;
}

void
hostCxnSleeping(Host h UNUSED, Connection c UNUSED)
{
}

void
hostCxnWaiting(Host h UNUSED, Connection c UNUSED)
{
}

void
hostDeleteIpv4Addr(Host h UNUSED)
{
}

bool
hostDropDeferred(Host h UNUSED)
{
    return false;
}

bool
hostGimmeArticle(Host h UNUSED, Connection c UNUSED)
{
    return false;
}

struct sockaddr *
hostIpAddr(Host h UNUSED)
{
    return NULL;
}

void
hostIpFailed(Host h UNUSED)
{
}

void
hostLogNoCheckMode(Host h UNUSED, bool on UNUSED, double low UNUSED,
                   double cur UNUSED, double high UNUSED)
{
}

unsigned int
hostMaxChecks(Host h UNUSED)
{
    return 1;
}

const char *
hostPassword(Host h UNUSED)
{
    return NULL;
}

const char *
hostPeerName(Host h UNUSED)
{
    return "peer";
}

void
hostRemoteStreams(Host h UNUSED, Connection c UNUSED, bool s UNUSED)
{
}

void
hostTakeBackArticle(Host h UNUSED, Connection c UNUSED, Article a UNUSED)
{
    takenBack++;
}

const char *
hostUsername(Host h UNUSED)
{
    return NULL;
}

bool
hostWantsStreaming(Host h UNUSED)
{
    return true;
}

void
printArticleInfo(Article a UNUSED, FILE *fp UNUSED, unsigned int i UNUSED)
{
}

bool
artContentsOk(Article a UNUSED)
{
    return true;
}

Buffer *
artGetNntpBuffers(Article a UNUSED)
{
    return NULL;
}

const char *
artMsgId(Article a UNUSED)
{
    return fakeMsgId;
}

int
artSize(Article a UNUSED)
{
    return 0;
}

unsigned int
artNntpBufferCount(Article a UNUSED)
{
    return 0;
}

EndPoint
newEndPoint(int fd UNUSED)
{
    return NULL;
}

void
delEndPoint(EndPoint ep UNUSED)
{
}

int
endPointFd(EndPoint ep UNUSED)
{
    return -1;
}

int
endPointErrno(EndPoint ep UNUSED)
{
    return 0;
}

int
prepareRead(EndPoint ep UNUSED, Buffer *b, EndpRWCB f UNUSED, void *d UNUSED,
            int minlen UNUSED)
{
    freeBufferArray(b);
    return 1;
}

int
prepareWrite(EndPoint ep UNUSED, Buffer *b UNUSED, EndpRWCB p UNUSED,
             EndpRWCB f UNUSED, void *d UNUSED)
{
    return 0;
}

bool
writeIsPending(EndPoint ep UNUSED)
{
    return writePending;
}

TimeoutId
prepareSleep(EndpTCB f UNUSED, int t UNUSED, void *d UNUSED)
{
    return 0;
}

TimeoutId
updateSleep(TimeoutId tid UNUSED, EndpTCB f UNUSED, int t UNUSED,
            void *d UNUSED)
{
    return 0;
}

bool
removeTimeout(TimeoutId tid UNUSED)
{
    return true;
}

void *
addWorkCallback(EndPoint ep UNUSED, EndpWorkCbk f UNUSED, void *d UNUSED)
{
    return NULL;
}

void
freeTimeoutQueue(void)
{
}

/* Count the warning emitted for an LF-only response. */
static void __attribute__((__format__(printf, 2, 0)))
count_warning(size_t len, const char *format, va_list args, int error)
{
    if (strcmp(format, "%s:%u remote not giving out CR characters") == 0)
        noCrWarnings++;
    message_log_stderr(len, format, args, error);
}

/* Save the duration from a connection checkpoint. */
static void __attribute__((__format__(printf, 2, 0)))
capture_notice(size_t len UNUSED, const char *format, va_list args,
               int error UNUSED)
{
    va_list copy;

    if (strstr(format, "checkpoint seconds") == NULL)
        return;
    va_copy(copy, args);
    (void) va_arg(copy, const char *);
    (void) va_arg(copy, unsigned int);
    checkpointSeconds = va_arg(copy, long);
    va_end(copy);
}

/* A streaming connection that is feeding and has no endpoint. */
static Connection
feeding_connection(void)
{
    Connection cxn;

    cxn = newConnection((Host) &fakeHost, 0, "peer.invalid", 0, 119, 0, 100,
                        50.0, 60.0, 20.0);
    if (cxn == NULL)
        sysbail("cannot create connection");
    cxn->state = cxnFeedingS;
    cxn->doesStreaming = true;
    cxn->timeCon = theTime();
    cxn->timeConElapsed = elapsed.tv_sec;
    cxn->timeConElapsed_checkpoint = elapsed.tv_sec;
    return cxn;
}

/* A non-streaming connection that is feeding and has no endpoint. */
static Connection
nonstreaming_connection(void)
{
    Connection cxn = feeding_connection();

    cxn->doesStreaming = false;
    return cxn;
}

/* Queue one article with fakeMsgId as waiting for a CHECK reply. */
static void
pending_check(Connection cxn)
{
    appendArtHolder(newArtHolder((Article) &fakeArticle), &cxn->checkRespHead,
                    &cxn->articleQTotal);
}

/* Queue one article as waiting for the response to an IHAVE body. */
static void
pending_take(Connection cxn)
{
    appendArtHolder(newArtHolder((Article) &fakeArticle), &cxn->takeRespHead,
                    &cxn->articleQTotal);
}

/* Drive one complete response through the connection's line reader. */
static void
read_response(Connection cxn, const char *response)
{
    char *storage = xstrdup(response);
    size_t length = strlen(storage);
    Buffer *bufs;

    delBuffer(cxn->respBuffer);
    cxn->respBuffer = newBufferByCharP(storage, length, length);
    bufs = makeBufferArray(bufferTakeRef(cxn->respBuffer), NULL);
    responseIsRead(NULL, IoDone, bufs, cxn);
}

int
main(void)
{
    Connection cxn;
    pid_t child;
    int status;
    char bare[] = "439";
    char crlf[] = "439 <a@test.invalid>\r\n";
    char empty[] = "439 <a@test.invalid>\n\r\n";
    char lf[] = "439 <a@test.invalid>\n";
    char refused[] = "439 <a@test.invalid>";
    char response235[] = "235";
    char response437[] = "437";
    static char storage[64];
    Buffer *bufs;
    unsigned int savedWarnings;

    plan(19);

    /* d_printf looks up the local host name once; avoid DNS for that. */
    innconf = xcalloc(1, sizeof(*innconf));
    if (setenv(INN_ENV_HOSTNAME, "localhost.test.invalid", 1) != 0)
        sysbail("cannot set %s", INN_ENV_HOSTNAME);
    message_handlers_notice(1, message_log_stderr);
    message_handlers_warn(1, count_warning);

    /* A body-stage response to the IHAVE command is unexpected.  Run each
       case in a child so that an assertion failure is reported cleanly. */
    cxn = nonstreaming_connection();
    pending_check(cxn);
    fflush(stdout);
    child = fork();
    if (child < 0)
        sysbail("cannot fork");
    if (child == 0) {
        alarm(10);
        processResponse235(cxn, response235);
        exit(cxn->state == cxnSleepingS && cxn->articleQTotal == 0
                     && cxn->checkRespHead == NULL && takenBack == 1
                     && cxnDeadCalls == 1
                 ? 0
                 : 1);
    }
    if (waitpid(child, &status, 0) != child)
        sysbail("cannot wait for child");
    if (WIFSIGNALED(status))
        diag("child died with signal %d", WTERMSIG(status));
    ok(WIFEXITED(status) && WEXITSTATUS(status) == 0,
       "unexpected 235 response puts the connection to sleep");

    cxn = nonstreaming_connection();
    pending_check(cxn);
    fflush(stdout);
    child = fork();
    if (child < 0)
        sysbail("cannot fork");
    if (child == 0) {
        alarm(10);
        processResponse437(cxn, response437);
        exit(cxn->state == cxnSleepingS && cxn->articleQTotal == 0
                     && cxn->checkRespHead == NULL && takenBack == 1
                     && cxnDeadCalls == 1
                 ? 0
                 : 1);
    }
    if (waitpid(child, &status, 0) != child)
        sysbail("cannot wait for child");
    if (WIFSIGNALED(status))
        diag("child died with signal %d", WTERMSIG(status));
    ok(WIFEXITED(status) && WEXITSTATUS(status) == 0,
       "unexpected 437 response puts the connection to sleep");

    cxn = nonstreaming_connection();
    pending_take(cxn);
    writePending = true;
    read_response(cxn, "235 article accepted\r\n");
    ok(accepted == 1 && cxn->takeRespHead == NULL && cxn->articleQTotal == 0
           && cxn->state == cxnFeedingS,
       "235 accepts an article while its body write is pending");
    writePending = false;
    bufs = makeBufferArray(newBuffer(0), NULL);
    ihaveBodyDone(NULL, IoDone, bufs, cxn);
    is_int(cxnIdleS, cxn->state,
           "235 connection becomes idle when the body write finishes");

    cxn = nonstreaming_connection();
    pending_take(cxn);
    writePending = false;
    read_response(cxn, "235 article accepted\r\n");
    ok(accepted == 2 && cxn->takeRespHead == NULL && cxn->articleQTotal == 0
           && cxn->state == cxnIdleS,
       "235 accepts an article after its body write finished");

    cxn = nonstreaming_connection();
    pending_take(cxn);
    writePending = true;
    read_response(cxn, "437 article rejected\r\n");
    ok(rejected == 1 && cxn->takeRespHead == NULL && cxn->articleQTotal == 0
           && cxn->state == cxnFeedingS,
       "437 rejects an article while its body write is pending");
    writePending = false;
    bufs = makeBufferArray(newBuffer(0), NULL);
    ihaveBodyDone(NULL, IoDone, bufs, cxn);
    is_int(cxnIdleS, cxn->state,
           "437 connection becomes idle when the body write finishes");

    cxn = nonstreaming_connection();
    pending_take(cxn);
    writePending = false;
    read_response(cxn, "437 article rejected\r\n");
    ok(rejected == 2 && cxn->takeRespHead == NULL && cxn->articleQTotal == 0
           && cxn->state == cxnIdleS,
       "437 rejects an article after its body write finished");

    writePending = true;

    /* A 439 reply without a message-ID to a pending CHECK.  Run it in a
       child process so that a crash is reported as a failure. */
    cxn = feeding_connection();
    pending_check(cxn);
    fflush(stdout);
    child = fork();
    if (child < 0)
        sysbail("cannot fork");
    if (child == 0) {
        alarm(10);
        processResponse439(cxn, bare);
        exit(cxn->state == cxnSleepingS && cxn->articleQTotal == 0
                     && takenBack == 1 && cxnDeadCalls == 1
                 ? 0
                 : 1);
    }
    if (waitpid(child, &status, 0) != child)
        sysbail("cannot wait for child");
    if (WIFSIGNALED(status))
        diag("child died with signal %d", WTERMSIG(status));
    ok(WIFEXITED(status) && WEXITSTATUS(status) == 0,
       "439 without message-ID puts the connection to sleep");

    /* A 439 reply with the message-ID still refuses the pending CHECK. */
    processResponse439(cxn, refused);
    ok(notWanted == 1 && cxn->checkRespHead == NULL && cxn->articleQTotal == 0,
       "439 with message-ID refuses the pending article");
    is_int(cxnFeedingS, cxn->state, "connection keeps feeding");

    /* Drive complete CRLF and LF-only responses through the line reader. */
    cxn = feeding_connection();
    pending_check(cxn);
    delBuffer(cxn->respBuffer);
    cxn->respBuffer =
        newBufferByCharP(crlf, sizeof(crlf) - 1, sizeof(crlf) - 1);
    bufs = makeBufferArray(bufferTakeRef(cxn->respBuffer), NULL);
    responseIsRead(NULL, IoDone, bufs, cxn);
    ok(notWanted == 2 && noCrWarnings == 0,
       "CRLF response is trimmed without a warning");

    notWanted = 0;
    noCrWarnings = 0;
    cxn = feeding_connection();
    pending_check(cxn);
    delBuffer(cxn->respBuffer);
    cxn->respBuffer = newBufferByCharP(lf, sizeof(lf) - 1, sizeof(lf) - 1);
    bufs = makeBufferArray(bufferTakeRef(cxn->respBuffer), NULL);
    responseIsRead(NULL, IoDone, bufs, cxn);
    ok(notWanted == 1 && noCrWarnings == 1,
       "LF response is retained and logs one warning");

    /* An LF-CR terminator leaves an empty line before the next response. */
    notWanted = 0;
    noCrWarnings = 0;
    cxn = feeding_connection();
    pending_check(cxn);
    delBuffer(cxn->respBuffer);
    cxn->respBuffer =
        newBufferByCharP(empty, sizeof(empty) - 1, sizeof(empty) - 1);
    bufs = makeBufferArray(bufferTakeRef(cxn->respBuffer), NULL);
    responseIsRead(NULL, IoDone, bufs, cxn);
    is_int(1, notWanted, "LF-CR response refuses one pending article");
    savedWarnings = noCrWarnings;
    is_int(1, savedWarnings, "LF-CR terminator logs one missing-CR warning");
    is_int(cxnSleepingS, cxn->state, "following empty line puts it to sleep");

    /* A response buffer starting with a bare LF.  The byte before the
       buffer is a CR that must be neither used nor overwritten. */
    cxn = feeding_connection();
    storage[0] = '\r';
    storage[1] = '\n';
    delBuffer(cxn->respBuffer);
    cxn->respBuffer = newBufferByCharP(storage + 1, sizeof(storage) - 2, 1);
    bufs = makeBufferArray(bufferTakeRef(cxn->respBuffer), NULL);
    responseIsRead(NULL, IoDone, bufs, cxn);
    is_int('\r', storage[0], "byte before the response buffer unchanged");
    is_int(cxnSleepingS, cxn->state, "empty response line puts it to sleep");

    /* Connection statistics must ignore a backward wall clock step. */
    PrivateTime = 10000;
    elapsed.tv_sec = 10;
    cxn = feeding_connection();
    PrivateTime -= 3600;
    elapsed.tv_sec = 15;
    message_handlers_notice(1, capture_notice);
    cxnLogStats(cxn, false);
    is_int(5, checkpointSeconds,
           "connection checkpoint uses the elapsed clock");

    return 0;
}
