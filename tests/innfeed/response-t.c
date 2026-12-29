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

/* Let the test say whether a connection is over TLS. */
#ifdef HAVE_FEED_TLS
#    define feed_encrypted fake_feed_encrypted
#endif

#include "../../innfeed/connection.c"
#undef inn_deadline_now

/*
 * Fakes for the Host, Article, EndPoint and config file code, so that the
 * response handling in connection.c can be driven without a peer.
 */
static int fakeHost;
static int fakeArticle, nextArticle;
static Article returnedArticle;
static const char fakeMsgId[] = "<a@test.invalid>";
static unsigned int accepted, deferred, rejected, takenBack, notWanted;
static unsigned int cxnDeadCalls, cxnGoneCalls, hostIpAddrCalls;
static bool dropDeferred;
static unsigned int noCrWarnings;
static int unexpectedResponse;
static long checkpointSeconds;
static EndpRWCB pendingRead, pendingWrite;
static bool failRead, useAuth;

/* The addresses of the peer and the one the Host hands out next.  As in
   host.c, hostIpFailed moves on to the next address and hostAddrFailed
   does so only while the failed address is the current one. */
static struct sockaddr_in peerAddrs[2];
static unsigned int currentAddr;

#ifdef HAVE_FEED_TLS
static bool fakeEncrypted;

bool
fake_feed_encrypted(int fd UNUSED)
{
    return fakeEncrypted;
}
#endif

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
    deferred++;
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

/* Only a closing connection may be deleted, and only once. */
bool
hostCxnGone(Host h UNUSED, Connection c)
{
    if (c->state != cxnDeadS || cxnGoneCalls++ != 0)
        die("unexpected connection deletion");
    return false;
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
    return dropDeferred;
}

bool
hostGimmeArticle(Host h UNUSED, Connection c UNUSED)
{
    return false;
}

struct sockaddr *
hostIpAddr(Host h UNUSED)
{
    hostIpAddrCalls++;
    return NULL;
}

void
hostIpFailed(Host h UNUSED)
{
    currentAddr = (currentAddr + 1) % 2;
}

void
hostAddrFailed(Host h, const struct sockaddr *addr, size_t len)
{
    if (len == sizeof(peerAddrs[0])
        && memcmp(&peerAddrs[currentAddr], addr, len) == 0)
        hostIpFailed(h);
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
hostTLSName(Host h UNUSED)
{
    return NULL;
}

const char *
hostPassword(Host h UNUSED)
{
    return useAuth ? "test-password" : NULL;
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
hostTakeBackArticle(Host h UNUSED, Connection c UNUSED, Article a)
{
    returnedArticle = a;
    takenBack++;
}

const char *
hostUsername(Host h UNUSED)
{
    return useAuth ? "test-user" : NULL;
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
    return 1024;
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
prepareRead(EndPoint ep UNUSED, Buffer *b, EndpRWCB f, void *d UNUSED,
            int minlen UNUSED)
{
    if (failRead)
        return 0;
    pendingRead = f;
    freeBufferArray(b);
    return 1;
}

int
prepareWrite(EndPoint ep UNUSED, Buffer *b, EndpRWCB p UNUSED, EndpRWCB f,
             void *d UNUSED)
{
    if (pendingWrite != NULL)
        return 0;
    pendingWrite = f;
    freeBufferArray(b);
    return 1;
}

bool
writeIsPending(EndPoint ep UNUSED)
{
    return pendingWrite != NULL;
}

TimeoutId
prepareSleep(EndpTCB f UNUSED, int t UNUSED, void *d UNUSED)
{
    return 1;
}

TimeoutId
updateSleep(TimeoutId tid, EndpTCB f UNUSED, int t UNUSED, void *d UNUSED)
{
    return tid;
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

/* Count LF-only warnings and record the code of an unexpected reply. */
static void __attribute__((__format__(printf, 2, 0)))
count_warning(size_t len, const char *format, va_list args, int error)
{
    if (strcmp(format, "%s:%u remote not giving out CR characters") == 0)
        noCrWarnings++;
    if (strcmp(format, "%s:%u cxnsleep response unexpected: %d") == 0) {
        va_list copy;

        va_copy(copy, args);
        (void) va_arg(copy, const char *);
        (void) va_arg(copy, unsigned int);
        unexpectedResponse = va_arg(copy, int);
        va_end(copy);
    }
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

/* Report the test result in the parent.  The child must exit with its
   result so that a failed assertion cannot stop the rest of the tests. */
static bool
in_child(const char *description)
{
    pid_t child;
    int status;

    fflush(stdout);
    child = fork();
    if (child < 0)
        sysbail("cannot fork");
    if (child == 0) {
        alarm(10);
        /* Count only the host callbacks made by this case. */
        accepted = deferred = rejected = notWanted = 0;
        takenBack = cxnDeadCalls = cxnGoneCalls = hostIpAddrCalls = 0;
        returnedArticle = NULL;
        return true;
    }
    if (waitpid(child, &status, 0) != child)
        sysbail("cannot wait for child");
    if (WIFSIGNALED(status))
        diag("child died with signal %d", WTERMSIG(status));
    ok(WIFEXITED(status) && WEXITSTATUS(status) == 0, "%s", description);
    return false;
}

/* A connection waiting for its peer's banner, with no endpoint. */
static Connection
connecting_connection(void)
{
    Connection cxn;

    cxn = newConnection((Host) &fakeHost, 0, "peer.invalid", 0, 119, 0, 100,
                        50.0, 60.0, 20.0);
    if (cxn == NULL)
        sysbail("cannot create connection");
    cxn->state = cxnConnectingS;
    pendingRead = getBanner;
    pendingWrite = NULL;
    return cxn;
}

/* A streaming connection that is feeding and has no endpoint. */
static Connection
feeding_connection(void)
{
    Connection cxn = connecting_connection();

    cxn->state = cxnFeedingS;
    pendingRead = responseIsRead;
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

/* Queue one article with fakeMsgId as waiting for a CHECK or IHAVE reply. */
static void
pending_check(Connection cxn)
{
    pendingWrite = commandWriteDone;
    cxn->readTimeout = RESPTOUT;
    appendArtHolder(newArtHolder((Article) &fakeArticle), &cxn->checkRespHead,
                    &cxn->articleQTotal);
}

/* Queue one article as waiting for a reply to an IHAVE body or TAKETHIS. */
static void
pending_take(Connection cxn)
{
    pendingWrite = cxn->doesStreaming ? commandWriteDone : ihaveBodyDone;
    cxn->readTimeout = RESPTOUT;
    appendArtHolder(newArtHolder((Article) &fakeArticle), &cxn->takeRespHead,
                    &cxn->articleQTotal);
}

/* The endpoint clears the pending write before calling its callback. */
static void
finish_write(Connection cxn, IoStatus status)
{
    EndpRWCB done = pendingWrite;

    ASSERT(done != NULL);
    pendingWrite = NULL;
    done(NULL, status, makeBufferArray(newBuffer(0), NULL), cxn);
}

/* Append as much of the reply as fits, as one read from the peer would. */
static size_t
read_chunk(Connection cxn, const char *data, size_t length)
{
    Buffer buf = cxn->respBuffer;
    EndpRWCB done = pendingRead;
    size_t used = bufferDataSize(buf);
    size_t count = MIN(length, bufferSize(buf) - used);

    if (count == 0)
        die("no room for the next read");
    memcpy((char *) bufferBase(buf) + used, data, count);
    bufferSetDataSize(buf, used + count);
    ASSERT(done != NULL);
    pendingRead = NULL;
    done(NULL, IoDone, makeBufferArray(bufferTakeRef(buf), NULL), cxn);
    return count;
}

/* Drive a response or part of one through the connection's line reader. */
static void
read_response(Connection cxn, const char *response)
{
    size_t length = strlen(response);

    if (read_chunk(cxn, response, length) != length)
        bail("response too long for test buffer");
}

/* The documented 8 KiB limit includes the line ending. */
static void
read_limit(Connection cxn, bool complete)
{
    char line[8192];
    size_t sent = 0;

    memset(line, 'x', sizeof(line));
    memcpy(line, "235 ", 4);
    if (complete)
        memcpy(line + sizeof(line) - 2, "\r\n", 2);
    while (sent < sizeof(line)) {
        if (cxnGoneCalls != 0 || cxn->state == cxnSleepingS)
            die("connection closed before the reply reached 8 KiB");
        sent += read_chunk(cxn, line + sent, sizeof(line) - sent);
    }
}

/* An idle connection, reached by sending one article. */
static Connection
idle_connection(void)
{
    Connection cxn = nonstreaming_connection();

    pending_take(cxn);
    finish_write(cxn, IoDone);
    read_response(cxn, "235 article accepted\r\n");
    ASSERT(cxn->state == cxnIdleS);
    return cxn;
}

/* A connection that is closing and has sent QUIT. */
static Connection
closing_connection(void)
{
    Connection cxn = idle_connection();

    cxnTerminate(cxn);
    ASSERT(cxn->state == cxnClosingS && pendingWrite == quitWritten);
    finish_write(cxn, IoDone);
    return cxn;
}

/* An unexpected reply must notify the host once and return just the
   article still in flight, if any. */
static bool
disconnected(Connection cxn, CxnState state, Article article)
{
    return cxn->state == state && cxn->articleQTotal == 0
           && cxn->checkRespHead == NULL && cxn->takeRespHead == NULL
           && cxnDeadCalls == 1 && takenBack == (article == NULL ? 0U : 1U)
           && returnedArticle == article;
}

/* A second reply can arrive after acceptance but before write completion.
   There is no article to refuse or reject, even with drop-deferred set. */
static void
check_unexpected_436(bool drop)
{
    Connection cxn;

    if (!in_child(drop ? "drop-deferred preserves the unexpected 436 code"
                       : "436 after acceptance returns no article"))
        return;

    dropDeferred = drop;
    unexpectedResponse = 0;
    cxn = nonstreaming_connection();
    pending_take(cxn);
    read_response(cxn, "235 article accepted\r\n");
    read_response(cxn, "436 try again later\r\n");
    exit(unexpectedResponse == 436 && accepted == 1 && notWanted == 0
                 && rejected == 0 && deferred == 0
                 && disconnected(cxn, cxnSleepingS, NULL)
             ? 0
             : 1);
}

/* A reply can empty the queue before the endpoint finishes the write.
   In that case closing must leave QUIT to the write completion callback. */
static void
check_shutdown(void (*stop)(Connection), bool flushing, unsigned int code)
{
    char description[100];
    Connection cxn;

    snprintf(description, sizeof(description),
             "%s%s defers QUIT after an early %u",
             stop == cxnClose ? "close" : "terminate",
             flushing ? " during flush" : "", code);
    if (!in_child(description))
        return;

    cxn = feeding_connection();
    cxn->doesStreaming = (code == 239);
    if (code == 435) {
        pending_check(cxn);
        read_response(cxn, "435 article not wanted\r\n");
    } else {
        pending_take(cxn);
        read_response(cxn, cxn->doesStreaming
                               ? "239 <a@test.invalid> accepted\r\n"
                               : "235 article accepted\r\n");
    }
    ASSERT(cxn->articleQTotal == 0 && cxn->state == cxnFeedingS);
    if (flushing)
        cxnFlush(cxn);
    stop(cxn);
    ASSERT(cxn->state == cxnClosingS && !cxn->quitWasIssued);
    finish_write(cxn, IoDone);
    ASSERT(pendingWrite == quitWritten && cxn->readBlockedTimerId == 0);
    finish_write(cxn, IoDone);
    ASSERT(pendingWrite == NULL && cxn->readBlockedTimerId != 0);
    exit(0);
}

#ifdef HAVE_FEED_TLS
/* A TLS attempt on the first peer address whose response timeout fires. */
static void
time_out_attempt(unsigned int ident)
{
    Connection cxn;

    cxn = newConnection((Host) &fakeHost, ident, "peer.invalid", 0, 119, 0,
                        100, 50.0, 60.0, 20.0);
    if (cxn == NULL)
        sysbail("cannot create connection");
    cxn->state = cxnConnectingS;
    memcpy(&cxn->addr, &peerAddrs[0], sizeof(peerAddrs[0]));
    cxn->addrLen = sizeof(peerAddrs[0]);
    cxn->readBlockedTimerId = 1;
    responseTimeoutCbk(cxn->readBlockedTimerId, cxn);
}
#endif

int
main(void)
{
    Connection cxn;
    char bare[] = "439";
    char crlf[] = "439 <a@test.invalid>\r\n";
    char empty[] = "439 <a@test.invalid>\n\r\n";
    char lf[] = "439 <a@test.invalid>\n";
    char refused[] = "439 <a@test.invalid>";
    char response205[] = "205";
    char response235[] = "235";
    char response437[] = "437";
    static char storage[64];
    Buffer *bufs;
    unsigned int n, savedWarnings;

    plan(56);

    /* d_printf looks up the local host name once; avoid DNS for that. */
    innconf = xcalloc(1, sizeof(*innconf));
    if (setenv(INN_ENV_HOSTNAME, "localhost.test.invalid", 1) != 0)
        sysbail("cannot set %s", INN_ENV_HOSTNAME);
    message_handlers_notice(1, message_log_stderr);
    message_handlers_warn(1, count_warning);

    /* A body-stage response to the IHAVE command is unexpected. */
    cxn = nonstreaming_connection();
    pending_check(cxn);
    if (in_child("unexpected 235 response puts the connection to sleep")) {
        processResponse235(cxn, response235);
        exit(disconnected(cxn, cxnSleepingS, (Article) &fakeArticle) ? 0 : 1);
    }

    cxn = nonstreaming_connection();
    pending_check(cxn);
    if (in_child("unexpected 437 response puts the connection to sleep")) {
        processResponse437(cxn, response437);
        exit(disconnected(cxn, cxnSleepingS, (Article) &fakeArticle) ? 0 : 1);
    }

    /* A 205 is premature while an article is still outstanding. */
    if (in_child("unexpected 205 during flush returns the article")) {
        cxn = nonstreaming_connection();
        pending_check(cxn);
        cxnFlush(cxn);
        processResponse205(cxn, response205);
        exit(disconnected(cxn, cxnSleepingS, (Article) &fakeArticle) ? 0 : 1);
    }

    if (in_child("unexpected 205 during close returns the article")) {
        cxn = nonstreaming_connection();
        pending_check(cxn);
        cxnClose(cxn);
        processResponse205(cxn, response205);
        exit(disconnected(cxn, cxnDeadS, (Article) &fakeArticle) ? 0 : 1);
    }

    if (in_child("335 before the IHAVE write finishes returns the article")) {
        cxn = nonstreaming_connection();
        pending_check(cxn);
        read_response(cxn, "335 send article\r\n");
        exit(disconnected(cxn, cxnSleepingS, (Article) &fakeArticle) ? 0 : 1);
    }

    check_unexpected_436(false);
    check_unexpected_436(true);

    if (in_child("early 235 accepts the article and waits to go idle")) {
        cxn = nonstreaming_connection();
        pending_take(cxn);
        read_response(cxn, "235 article accepted\r\n");
        ASSERT(accepted == 1 && cxn->takeRespHead == NULL);
        ASSERT(cxn->articleQTotal == 0 && cxn->state == cxnFeedingS);
        finish_write(cxn, IoDone);
        ASSERT(cxn->state == cxnIdleS);
        exit(0);
    }

    cxn = nonstreaming_connection();
    pending_take(cxn);
    finish_write(cxn, IoDone);
    ok(cxn->readBlockedTimerId != 0 && pendingWrite == NULL,
       "body write starts a timer while awaiting a response");
    read_response(cxn, "235 article accepted\r\n");
    ok(accepted == 1 && cxn->takeRespHead == NULL && cxn->articleQTotal == 0
           && cxn->state == cxnIdleS && cxn->readBlockedTimerId == 0,
       "235 accepts an article after its body write finished");

    if (in_child("early 437 rejects the article and waits to go idle")) {
        cxn = nonstreaming_connection();
        pending_take(cxn);
        read_response(cxn, "437 article rejected\r\n");
        ASSERT(rejected == 1 && cxn->takeRespHead == NULL);
        ASSERT(cxn->articleQTotal == 0 && cxn->state == cxnFeedingS);
        finish_write(cxn, IoDone);
        ASSERT(cxn->state == cxnIdleS);
        exit(0);
    }

    cxn = nonstreaming_connection();
    pending_take(cxn);
    finish_write(cxn, IoDone);
    read_response(cxn, "437 article rejected\r\n");
    ok(rejected == 1 && cxn->takeRespHead == NULL && cxn->articleQTotal == 0
           && cxn->state == cxnIdleS,
       "437 rejects an article after its body write finished");

    if (in_child("drop-deferred counts a 436 to IHAVE as refused")) {
        dropDeferred = true;
        cxn = nonstreaming_connection();
        pending_check(cxn);
        finish_write(cxn, IoDone);
        read_response(cxn, "436 try again later\r\n");
        exit(notWanted == 1 && rejected == 0 && deferred == 0
                     && cxn->checksRefused == 1 && cxn->checkRespHead == NULL
                     && cxn->articleQTotal == 0 && cxn->state == cxnIdleS
                 ? 0
                 : 1);
    }

    if (in_child("drop-deferred counts a 436 after the body as rejected")) {
        dropDeferred = true;
        cxn = nonstreaming_connection();
        pending_take(cxn);
        finish_write(cxn, IoDone);
        read_response(cxn, "436 try again later\r\n");
        exit(rejected == 1 && notWanted == 0 && deferred == 0
                     && cxn->takesRejected == 1 && cxn->takeRespHead == NULL
                     && (int) cxn->takesSizeRejected
                            == artSize((Article) &fakeArticle)
                     && cxn->articleQTotal == 0 && cxn->state == cxnIdleS
                 ? 0
                 : 1);
    }

    /* A 439 reply without a message-ID to a pending CHECK. */
    cxn = feeding_connection();
    pending_check(cxn);
    if (in_child("439 without message-ID puts the connection to sleep")) {
        processResponse439(cxn, bare);
        exit(cxn->state == cxnSleepingS && cxn->articleQTotal == 0
                     && takenBack == 1 && cxnDeadCalls == 1
                 ? 0
                 : 1);
    }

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
    pending_check(cxn);
    storage[0] = '\r';
    storage[1] = '\n';
    delBuffer(cxn->respBuffer);
    cxn->respBuffer = newBufferByCharP(storage + 1, sizeof(storage) - 2, 1);
    bufs = makeBufferArray(bufferTakeRef(cxn->respBuffer), NULL);
    responseIsRead(NULL, IoDone, bufs, cxn);
    is_int('\r', storage[0], "byte before the response buffer unchanged");
    is_int(cxnSleepingS, cxn->state, "empty response line puts it to sleep");

    /* The host may give us another article before the write finishes. */
    if (in_child(
            "finishing the body after an early 235 sends the next IHAVE")) {
        cxn = nonstreaming_connection();
        pending_take(cxn);
        read_response(cxn, "235 article accepted\r\n");
        if (!cxnTakeArticle(cxn, (Article) &nextArticle))
            die("cannot queue next article");
        finish_write(cxn, IoDone);
        ASSERT(pendingWrite == commandWriteDone && cxn->checkHead == NULL);
        ASSERT(cxn->checkRespHead != NULL);
        ASSERT(cxn->checkRespHead->article == (Article) &nextArticle);
        ASSERT(cxn->readBlockedTimerId == 0);
        exit(0);
    }

    if (in_child("early 436 with timeouts disabled sends the next IHAVE")) {
        cxn = nonstreaming_connection();
        pending_take(cxn);
        cxn->readTimeout = 0;
        read_response(cxn, "436 try again later\r\n");
        ASSERT(deferred == 1 && notWanted == 0 && rejected == 0);
        if (!cxnTakeArticle(cxn, (Article) &nextArticle))
            die("cannot queue next article");
        finish_write(cxn, IoDone);
        ASSERT(pendingWrite == commandWriteDone && cxn->checkRespHead != NULL);
        ASSERT(cxn->checkRespHead->article == (Article) &nextArticle);
        exit(0);
    }

    if (in_child("flushing connection sends QUIT after an early 437")) {
        cxn = nonstreaming_connection();
        pending_take(cxn);
        cxnFlush(cxn);
        read_response(cxn, "437 article rejected\r\n");
        finish_write(cxn, IoDone);
        ASSERT(pendingWrite == quitWritten && cxn->readBlockedTimerId == 0);
        exit(0);
    }

    if (in_child("periodic flush sends QUIT after an early 235")) {
        cxn = nonstreaming_connection();
        pending_take(cxn);
        read_response(cxn, "235 article accepted\r\n");
        cxn->flushTimerId = 1;
        flushCxnCbk(cxn->flushTimerId, cxn);
        finish_write(cxn, IoDone);
        ASSERT(cxn->state == cxnFlushingS && pendingWrite == quitWritten);
        ASSERT(cxn->quitWasIssued && cxn->readBlockedTimerId == 0);
        exit(0);
    }

    /* Each partial and complete AUTHINFO reply owns a buffer reference.
       After a reload the same connection may no longer need to log in. */
    if (in_child("reconnect without credentials after AUTHINFO")) {
        cxn = connecting_connection();
        useAuth = true;
        read_response(cxn, "200 ready\r\n");
        ASSERT(pendingWrite == authUserIssued);
        finish_write(cxn, IoDone);
        read_response(cxn, "381 ");
        read_response(cxn, "password required\r\n");
        ASSERT(pendingWrite == authPassIssued);
        finish_write(cxn, IoDone);
        read_response(cxn, "281 ");
        read_response(cxn, "authentication accepted\r\n");
        ASSERT(cxn->authenticated && pendingWrite == modeCmdIssued);
        finish_write(cxn, IoDone);
        read_response(cxn, "203 streaming permitted\r\n");
        ASSERT(cxn->state == cxnIdleS);

        abortConnection(cxn);
        useAuth = false;
        cxn->state = cxnConnectingS;
        pendingRead = getBanner;
        read_response(cxn, "200 ready\r\n");
        ASSERT(!cxn->authenticated && pendingWrite == modeCmdIssued);
        finish_write(cxn, IoDone);
        read_response(cxn, "203 streaming permitted\r\n");
        exit(cxn->state == cxnIdleS && bufferRefCount(cxn->respBuffer) == 1
                 ? 0
                 : 1);
    }

    /* A periodic close during setup must try to reconnect even with an
       empty queue.  Count the address lookup since the fake host returns
       no address and the connection then goes to sleep. */
    if (in_child("periodic flush during connection setup reconnects")) {
        cxn = connecting_connection();
        cxn->flushTimerId = 1;
        flushCxnCbk(cxn->flushTimerId, cxn);
        exit(hostIpAddrCalls == 1 && cxn->state == cxnSleepingS
                     && cxn->articleQTotal == 0
                 ? 0
                 : 1);
    }

    if (in_child("closing connection sends QUIT after an early 235")) {
        cxn = nonstreaming_connection();
        pending_take(cxn);
        cxnClose(cxn);
        read_response(cxn, "235 article accepted\r\n");
        finish_write(cxn, IoDone);
        ASSERT(pendingWrite == quitWritten && cxn->readBlockedTimerId == 0);
        exit(0);
    }

    /* Only the next article should be returned if the body write fails. */
    if (in_child(
            "failed write after an early 437 returns the queued article")) {
        cxn = nonstreaming_connection();
        pending_take(cxn);
        read_response(cxn, "437 article rejected\r\n");
        if (!cxnTakeArticle(cxn, (Article) &nextArticle))
            die("cannot queue next article");
        finish_write(cxn, IoFailed);
        ASSERT(cxn->state == cxnSleepingS && cxn->articleQTotal == 0);
        ASSERT(takenBack == 1 && returnedArticle == (Article) &nextArticle);
        exit(0);
    }

    /* Without another article, sleeping used to fail validation. */
    if (in_child("failed write after an early 235 sleeps without retrying")) {
        cxn = nonstreaming_connection();
        pending_take(cxn);
        read_response(cxn, "235 article accepted\r\n");
        finish_write(cxn, IoFailed);
        exit(cxn->state == cxnSleepingS && takenBack == 0 ? 0 : 1);
    }

    check_shutdown(cxnClose, false, 235);
    check_shutdown(cxnTerminate, false, 235);
    check_shutdown(cxnClose, true, 235);
    check_shutdown(cxnTerminate, true, 235);
    check_shutdown(cxnClose, false, 239);
    check_shutdown(cxnTerminate, false, 239);
    check_shutdown(cxnClose, true, 239);
    check_shutdown(cxnTerminate, true, 239);
    check_shutdown(cxnTerminate, false, 435);

    /* A malformed reply to QUIT must not leave the dead connection behind,
       or innfeed never exits after a flush or shutdown. */
    if (in_child("malformed reply to QUIT deletes the closing connection")) {
        cxn = closing_connection();
        read_response(cxn, "goodbye\r\n");
        exit(cxnDeadCalls == 1 && cxnGoneCalls == 1 ? 0 : 1);
    }

    /* An incomplete reply needs both room in the buffer and another read. */
    if (in_child("failed buffer expansion deletes the closing connection")) {
        char fixed[4];

        cxn = closing_connection();
        delBuffer(cxn->respBuffer);
        cxn->respBuffer = newBufferByCharP(fixed, sizeof(fixed) - 1, 0);
        read_response(cxn, "205");
        exit(cxnDeadCalls == 1 && cxnGoneCalls == 1 ? 0 : 1);
    }
    if (in_child("failure to queue a read deletes the closing connection")) {
        cxn = closing_connection();
        failRead = true;
        read_response(cxn, "205");
        exit(cxnDeadCalls == 1 && cxnGoneCalls == 1 ? 0 : 1);
    }

    if (in_child("short unfinished reply does not grow the buffer")) {
        cxn = idle_connection();
        for (n = 0; n < 100; n++)
            read_response(cxn, "x");
        exit(cxn->state == cxnIdleS
                     && bufferSize(cxn->respBuffer) == BUFFER_SIZE
                 ? 0
                 : 1);
    }

    if (in_child("an 8 KiB reply including CRLF is accepted")) {
        cxn = nonstreaming_connection();
        pending_take(cxn);
        finish_write(cxn, IoDone);
        read_limit(cxn, true);
        exit(cxn->state == cxnIdleS && accepted == 1 ? 0 : 1);
    }

    if (in_child("an unfinished 8 KiB reply puts the connection to sleep")) {
        cxn = idle_connection();
        read_limit(cxn, false);
        exit(cxn->state == cxnSleepingS && bufferSize(cxn->respBuffer) <= 8192
                 ? 0
                 : 1);
    }

    if (in_child("an unfinished 8 KiB reply to QUIT ends the connection")) {
        cxn = closing_connection();
        read_limit(cxn, false);
        exit(cxnDeadCalls == 1 && cxnGoneCalls == 1 ? 0 : 1);
    }

    /* A work callback scheduled for a missing article can still run. */
    if (in_child("a pending work callback leaves QUIT to the writer")) {
        cxn = feeding_connection();
        pending_take(cxn);
        read_response(cxn, "239 <a@test.invalid> accepted\r\n");
        cxnFlush(cxn);
        cxnWorkProc(NULL, cxn);
        ASSERT(cxn->state == cxnFlushingS && !cxn->quitWasIssued);
        finish_write(cxn, IoDone);
        ASSERT(pendingWrite == quitWritten);
        exit(0);
    }

    if (in_child("an early 435 allows the next IHAVE after the write")) {
        cxn = nonstreaming_connection();
        pending_check(cxn);
        read_response(cxn, "435 article not wanted\r\n");
        if (!cxnTakeArticle(cxn, (Article) &nextArticle))
            die("cannot queue next article");
        finish_write(cxn, IoDone);
        ASSERT(pendingWrite == commandWriteDone
               && cxn->readBlockedTimerId == 0);
        ASSERT(cxn->checkRespHead != NULL);
        ASSERT(cxn->checkRespHead->article == (Article) &nextArticle);
        exit(0);
    }

    /* If the write finishes first, wait for the reply before sending QUIT. */
    cxn = nonstreaming_connection();
    pending_check(cxn);
    cxnTerminate(cxn);
    finish_write(cxn, IoDone);
    ok(pendingWrite == NULL && cxn->readBlockedTimerId != 0,
       "termination waits for the outstanding IHAVE response");

    cxn = feeding_connection();
    pending_take(cxn);
    cxnClose(cxn);
    finish_write(cxn, IoDone);
    ok(pendingWrite == NULL && cxn->readBlockedTimerId != 0,
       "close waits for the outstanding TAKETHIS response");

    /* With no write in progress, termination can send QUIT immediately. */
    pendingWrite = NULL;
    cxn = nonstreaming_connection();
    appendArtHolder(newArtHolder((Article) &nextArticle), &cxn->checkHead,
                    &cxn->articleQTotal);
    takenBack = 0;
    cxnTerminate(cxn);
    ok(takenBack == 1 && returnedArticle == (Article) &nextArticle
           && pendingWrite == quitWritten,
       "termination returns the unsent article and sends QUIT immediately");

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

    /* Two TLS attempts on the same address time out: the peer moves on to
       its next address once, not back to the one that failed. */
#ifdef HAVE_FEED_TLS
    peerAddrs[0].sin_family = AF_INET;
    peerAddrs[0].sin_port = htons(119);
    peerAddrs[0].sin_addr.s_addr = htonl(0xc0000201UL);
    peerAddrs[1] = peerAddrs[0];
    peerAddrs[1].sin_addr.s_addr = htonl(0xc0000202UL);
    currentAddr = 0;
    fakeEncrypted = true;
    time_out_attempt(1);
    time_out_attempt(2);
    fakeEncrypted = false;
    is_int(1, currentAddr, "two timeouts on one address move on once");
#else
    skip("feed TLS not supported");
#endif

    return 0;
}
