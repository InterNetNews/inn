/* Test deferred article retries, queue limits, closing a host, articles given
   back by connections and articles for a peer that is closing. */

#define LIBTEST_NEW_FORMAT 1

#include "portable/system.h"
#include "portable/clock.h"
#include <poll.h>
#include <signal.h>

#include "inn/innconf.h"
#include "inn/messages.h"
#include "tap/basic.h"
#include "tap/string.h"

#include "../../innfeed/endpoint.h"

static struct timeval elapsed;
static time_t send_delay;
static time_t retry_at;
static EndpTCB retry_callback;
static TimeoutId retry_id;
static size_t queue_space;
static unsigned int idle_calls;
static unsigned int articles_spooled;
static struct host_s *closing_host;
static Connection stale_connections[4];
static unsigned int terminate_calls;
static unsigned int stale_calls;

/* Let send_delay seconds pass after the next reading, as while sending. */
static struct timeval
read_clock(void)
{
    struct timeval now = elapsed;

    elapsed.tv_sec += send_delay;
    send_delay = 0;
    return now;
}

/* Record the deadline and register the timer so hostClose can cancel it. */
static TimeoutId
record_sleep(EndpTCB callback, int seconds, void *data)
{
    retry_callback = callback;
    retry_at = elapsed.tv_sec + seconds;
    retry_id = prepareSleep(callback, seconds, data);
    return retry_id;
}

#define inn_deadline_now() read_clock()
#define prepareSleep       record_sleep
#define cxnCheckstate      fake_cxn_checkstate
#define cxnQueueArticle    fake_cxn_queue_article
#define cxnQueueSpace      fake_cxn_queue_space
#define cxnTakeArticle     fake_cxn_take_article
#define cxnTerminate       fake_cxn_terminate
#define delTape            fake_del_tape
#define getArticle         fake_get_article
#define listenerHostIsIdle fake_listener_host_is_idle
#define tapeTakeArticle    fake_tape_take_article
#include "../../innfeed/host.c"
#undef tapeTakeArticle
#undef listenerHostIsIdle
#undef getArticle
#undef delTape
#undef cxnTerminate
#undef cxnTakeArticle
#undef cxnQueueSpace
#undef cxnQueueArticle
#undef cxnCheckstate
#undef prepareSleep
#undef inn_deadline_now

bool
fake_cxn_queue_article(Connection cxn UNUSED, Article article)
{
    delArticle(article);
    return true;
}

size_t
fake_cxn_queue_space(Connection cxn UNUSED)
{
    return queue_space;
}

/* Delete the connection at once, as for one that is not connected.  The real
   host is freed with its last connection, so any later use of the array finds
   stale connections in every slot. */
void
fake_cxn_terminate(Connection cxn)
{
    unsigned int i;
    bool more = false;

    if (closing_host->connections == stale_connections) {
        stale_calls++;
        return;
    }
    terminate_calls++;
    for (i = 0; i < closing_host->maxConnections; i++) {
        if (closing_host->connections[i] == cxn)
            closing_host->connections[i] = NULL;
        else if (closing_host->connections[i] != NULL)
            more = true;
    }
    if (!more)
        closing_host->connections = stale_connections;
}

/* What the fakes below need to know about a connection. */
struct connection_s {
    Host host;
    bool fails;   /* fails to connect at once when offered an article */
    bool missing; /* finds that the article is no longer in the spool */
    unsigned int offers;
    bool restored;
};

bool
fake_cxn_checkstate(Connection cxn UNUSED)
{
    return true;
}

/* Like cxnTakeArticle, a connection that fails to connect at once gives the
   article back before it returns, and refuses another one until then. */
bool
fake_cxn_take_article(Connection cxn, Article article)
{
    cxn->offers++;
    if (cxn->missing)
        hostArticleIsMissing(cxn->host, cxn, article);
    else if (!cxn->fails)
        delArticle(article);
    else if (cxn->offers > 1)
        return false;
    else {
        GivingBack previous = cxn->host->givingBack;

        hostTakeBackArticle(cxn->host, cxn, article);
        cxn->restored = cxn->host->givingBack == previous;
    }
    return true;
}

Article
fake_get_article(Tape tape UNUSED)
{
    return NULL;
}

void
fake_tape_take_article(Tape tape UNUSED, Article article)
{
    articles_spooled++;
    delArticle(article);
}

void
fake_del_tape(Tape tape UNUSED)
{
}

void
fake_listener_host_is_idle(InnListener listener UNUSED, Host host)
{
    idle_calls++;
    hostClose(host);
}

/* The host and the connection each hold a reference to the article. */
static Article
processed_article(Host host, const char *id)
{
    Article article = newArticle("article", id);

    queueArticle(artTakeRef(article), &host->processed, &host->processedTail,
                 0);
    return article;
}

/* Simulate expiry without waiting for the real clock. */
static void
fire_timer(Host host)
{
    if (!removeTimeout(host->deferredId))
        bail("no deferred article timer");
    retry_callback(host->deferredId, host);
}

static void
check_retries(int step, int delay)
{
    struct host_s host = {0};
    struct host_param_s params = {0};
    Article first, second, article;

    /* A nonempty backlog keeps retries queued without a live connection.
       A non-NULL tape tells the host it is not shutting down. */
    host.params = &params;
    host.myTape = xmalloc(1);
    queueArticle(newArticle("pending", "<pending@example.org>"), &host.queued,
                 &host.queuedTail, 0);
    host.backlog = 1;

    PrivateTime = 10000;
    elapsed.tv_sec = 0;
    retry_callback = NULL;
    first = processed_article(&host, "<first@example.org>");
    hostArticleDeferred(&host, NULL, first);
    if (retry_callback == NULL)
        bail("no deferred article timer");
    elapsed.tv_sec = 2;
    PrivateTime += 2;
    second = processed_article(&host, "<second@example.org>");
    hostArticleDeferred(&host, NULL, second);
    is_int(5, retry_at, "second deferral preserves the first deadline");

    /* Sending can take longer than the time left to the next retry. */
    elapsed.tv_sec = 5;
    PrivateTime += 3 + step;
    retry_at = 0;
    send_delay = delay;
    fire_timer(&host);
    ok(host.backlog == 2 && host.queuedTail->article == first
           && host.deferLen == 1 && host.deferred != NULL
           && host.deferred->article == second,
       "only the first article is due after a %+d second step", step);
    is_int(delay > 2 ? 5 + delay : 7, retry_at,
           "retry respects its deadline after a %d second send", delay);

    elapsed.tv_sec = retry_at;
    PrivateTime += 2;
    if (host.deferredId != 0 && retry_at == elapsed.tv_sec)
        fire_timer(&host);
    ok(host.backlog == 3 && host.queuedTail->article == second
           && host.deferLen == 0 && host.deferredId == 0,
       "second article requeued and timer cleared after a %+d second step",
       step);

    while ((article = remHead(&host.queued, &host.queuedTail)) != NULL)
        delArticle(article);
    while ((article = remHead(&host.deferred, &host.deferredTail)) != NULL)
        delArticle(article);
    free(host.myTape);
}

static void
check_full_queue(size_t space)
{
    struct host_s host = {0};
    struct host_param_s params = {0};
    unsigned int saved = hostHighwater;
    Article article;

    host.params = &params;
    host.myTape = (Tape) &host;
    params.peerName = (char *) "peer";
    params.maxChecks = 1;
    hostHighwater = 1;
    queue_space = space;
    articles_spooled = 0;
    queueArticle(newArticle("pending", "<pending@example.org>"), &host.queued,
                 &host.queuedTail, 0);
    host.backlog = 1;
    article = processed_article(&host, "<retry@example.org>");

    hostArticleDeferred(&host, (Connection) &host, article);
    if (space > 0) {
        ok(host.backlog == 0 && host.processed != NULL,
           "connection takes the queued article");
        ok(articles_spooled == 0 && host.deferLen == 1 && host.deferred != NULL
               && host.deferred->article == article,
           "retry stays in memory at the queue limit");
    } else {
        ok(articles_spooled == 1 && host.deferLen == 0 && host.backlog == 1,
           "retry goes to tape when the connection has no free slot");
    }
    hostClose(&host);
    hostHighwater = saved;
}

static void
check_last_deferred_article(void)
{
    struct host_s host = {0};
    struct host_param_s params = {0};
    Article article;

    host.params = &params;
    host.myTape = (Tape) &host;
    params.peerName = (char *) "peer";
    params.maxChecks = 1;
    queue_space = 1;
    idle_calls = 0;
    articles_spooled = 0;
    retry_id = 0;
    article = processed_article(&host, "<last@example.org>");

    /* The last processed article lets a batch listener close the host. */
    hostArticleDeferred(&host, (Connection) &host, article);
    is_int(1, idle_calls, "last deferred article makes the host idle");
    ok(articles_spooled == 1 && host.deferred == NULL && host.deferLen == 0,
       "batch close writes the last deferred article to tape");
    ok(retry_id != 0 && !removeTimeout(retry_id) && host.deferredId == 0,
       "host close cancels the retry timer");
}

/* A peer can end a connection in a low slot while the others stay open. */
static void
check_close_empty_slots(void)
{
    struct host_s host = {0};
    struct host_param_s params = {0};
    Connection connections[4] = {NULL};
    unsigned int i;

    host.params = &params;
    host.myTape = (Tape) &host;
    host.connections = connections;
    host.maxConnections = 4;
    params.peerName = (char *) "peer";
    connections[1] = (Connection) &host;
    connections[2] = (Connection) &params;
    for (i = 0; i < 4; i++)
        stale_connections[i] = (Connection) &host;
    closing_host = &host;
    terminate_calls = 0;
    stale_calls = 0;

    hostClose(&host);
    is_int(2, terminate_calls,
           "close terminates the connections after an empty slot");
    is_int(0, stale_calls, "close stops after the last connection");
}

enum idle_work {
    NO_ARTICLE,
    QUEUED_ARTICLE,
    PROCESSED_ARTICLE
};

/* The first connection is torn down and gives back the last article.  The
   second one finds that it is gone, which leaves the host with nothing to do.
   A batch listener must not close the first connection before it is done. */
static void
check_idle_in_give_back(enum idle_work work)
{
    static const char *const modes[] = {"no article", "queued article",
                                        "article in progress"};
    struct host_s host = {0};
    struct host_param_s params = {0};
    struct connection_s cxns[2] = {{0}};
    Connection connections[2] = {&cxns[0], &cxns[1]};
    bool active[2] = {true, true};
    bool sleeping[2] = {false, false};
    const char *mode = modes[work];
    Article article;

    host.params = &params;
    host.myTape = (Tape) &host;
    params.peerName = (char *) "peer";
    params.maxChecks = 1;
    queue_space = 1;
    cxns[0].host = cxns[1].host = &host;
    cxns[1].missing = true;
    host.connections = connections;
    host.cxnActive = active;
    host.cxnSleeping = sleeping;
    host.maxConnections = 2;
    host.activeCxns = 2;
    closing_host = &host;
    idle_calls = 0;
    terminate_calls = 0;
    retry_id = 0;

    article = processed_article(&host, "<gone@example.org>");
    hostTakeBackArticle(&host, connections[0], article);
    ok(idle_calls == 0 && terminate_calls == 0,
       "%s: host not closed while an article is given back", mode);
    ok(retry_id != 0 && retry_at == elapsed.tv_sec,
       "%s: idle check is due immediately", mode);
    if (work == QUEUED_ARTICLE) {
        queueArticle(newArticle("article", "<new@example.org>"), &host.queued,
                     &host.queuedTail, 0);
        host.backlog = 1;
    } else if (work == PROCESSED_ARTICLE)
        delArticle(processed_article(&host, "<new@example.org>"));

    /* The check from the main loop closes a host that is still idle. */
    if (retry_id != 0 && removeTimeout(retry_id))
        retry_callback(retry_id, &host);
    is_int(work == NO_ARTICLE ? 1 : 0, idle_calls,
           "%s: idle check after the give-back", mode);
    if (work != NO_ARTICLE)
        hostClose(&host);
    is_int(2, terminate_calls, "%s: both connections closed", mode);
}

/* An idle check must not outlive the host, even if the last connection
   disappears without a call to hostClose. */
static void
check_idle_cancellation(bool close_first)
{
    HostParams params = newHostParams(NULL);
    struct connection_s cxns[2] = {{0}};
    struct giving_back_s giving_back = {&cxns[0], NULL};
    Host host = xcalloc(1, sizeof(*host));

    params->peerName = xstrdup("peer");
    params->maxChecks = 1;
    host->params = params;
    host->myTape = (Tape) host;
    gHostList = host;
    gHostCount = 1;
    queue_space = 1;
    retry_id = 0;

    host->givingBack = &giving_back;
    hostGimmeArticle(host, &cxns[1]);
    if (close_first) {
        TimeoutId first = retry_id;

        hostGimmeArticle(host, &cxns[1]);
        ok(first != 0 && (first == retry_id || !removeTimeout(first)),
           "a second idle report leaves no extra timer");
    }
    host->givingBack = NULL;

    if (close_first) {
        hostClose(host);
        ok(retry_id != 0 && !removeTimeout(retry_id),
           "host close cancels the idle check");
    }
    delHost(host);
    if (!close_first)
        ok(retry_id != 0 && !removeTimeout(retry_id),
           "deleting the host directly cancels the idle check");
}

/* The first connection was feeding and is torn down, so it gives its article
   back.  The second one is waiting and fails to connect at once.  The third
   one is waiting too and may be usable. */
static void
check_nested_take_back(bool min_queue, bool usable)
{
    struct host_s host = {0};
    struct host_param_s params = {0};
    struct connection_s cxns[3] = {{0}};
    Connection connections[3];
    bool active[3] = {true, false, false};
    bool sleeping[3] = {false, false, false};
    const char *mode = min_queue ? "shortest queue" : "first free";
    unsigned int i;
    Article article;

    host.params = &params;
    host.myTape = (Tape) &host;
    params.peerName = (char *) "peer";
    params.maxChecks = 1;
    params.minQueueCxn = min_queue;
    queue_space = 0;
    for (i = 0; i < 3; i++) {
        cxns[i].host = &host;
        connections[i] = &cxns[i];
    }
    cxns[1].fails = true;
    cxns[2].fails = !usable;
    host.connections = connections;
    host.cxnActive = active;
    host.cxnSleeping = sleeping;
    host.maxConnections = 3;
    host.activeCxns = 1;
    article = processed_article(&host, "<back@example.org>");

    hostTakeBackArticle(&host, connections[0], article);
    ok(host.givingBack == NULL && cxns[1].restored
           && (usable || cxns[2].restored),
       "%s: each return restores the excluded connections", mode);
    ok(cxns[0].offers == 0 && cxns[1].offers == 1,
       "%s: no offer to a connection giving the article back", mode);
    is_int(1, cxns[2].offers, "%s: third connection tried once", mode);
    if (usable)
        ok(host.queued == NULL && host.backlog == 0 && host.processed != NULL
               && host.processed->article == article,
           "%s: third connection has the article", mode);
    else
        ok(host.processed == NULL && host.backlog == 1 && host.queued != NULL
               && host.queued->article == article,
           "%s: article waits in the host queue", mode);

    while ((article = remHead(&host.processed, &host.processedTail)) != NULL)
        delArticle(article);
    while ((article = remHead(&host.queued, &host.queuedTail)) != NULL)
        delArticle(article);
}

/* Stop the main loop once the listener has read its input.  The loop may
   still call select, so leave it a timer. */
static void
stop_when_read(TimeoutId tid UNUSED, void *data)
{
    struct pollfd *input = data;

    if (poll(input, 1, 0) == 0) {
        prepareSleep(NULL, 0, NULL);
        stopRun();
    } else
        prepareSleep(stop_when_read, 0, data);
}

/* The listener still knows a removed peer whose last connection is closing.
   It must not get the article, nor be added again as a dynamic peer. */
static void
check_closing_peer(bool dynamic)
{
    static const char command[] =
        "article <late@example.org> peer active back\n";
    static const char dropped[] = "article <late@example.org> peer\n";
    const char *mode = dynamic ? "dynamic peers" : "configured peers";
    struct host_s host = {0}, active = {0};
    struct host_s old = {0}, back = {0};
    struct host_param_s params = {0}, other = {0};
    struct host_param_s restored = {0};
    struct pollfd input = {0};
    scope config = {0}; /* use the default backlog directory */
    char records[BUFSIZ] = "";
    char *path;
    int fds[2];
    EndPoint ep;
    InnListener listener;
    FILE *file;

    alarm(60);
    host.params = &params; /* hostClose has set host.myTape to NULL */
    params.peerName = (char *) "peer";
    params.maxChecks = 1;
    active.params = &other;
    other.peerName = (char *) "active";
    other.maxChecks = 1;
    active.myTape = (Tape) &active;
    if (pipe(fds) < 0 || write(fds[1], command, strlen(command)) < 0)
        sysbail("cannot write to pipe");
    ep = newEndPoint(fds[0]);
    listener = newListener(ep, false, dynamic);
    if (!listenerAddPeer(listener, &host)
        || !listenerAddPeer(listener, &active))
        bail("cannot add peer");

    /* A second reload puts "back" in the configuration before its old
       connection has finished closing.  newHost prepends to gHostList. */
    restored.peerName = (char *) "back";
    restored.maxChecks = 1;
    old.params = &restored;
    old.listener = listener;
    gHostList = &old;
    if (!listenerAddPeer(listener, &old))
        bail("cannot add the old host");
    ok(findHostByName(restored.peerName) == NULL,
       "%s: reload skips the closing host", mode);
    back.params = &restored;
    back.listener = listener;
    back.myTape = (Tape) &back;
    back.next = &old;
    gHostList = &back;
    if (!listenerAddPeer(listener, &back))
        bail("cannot restore peer");
    ok(findHostByName(restored.peerName) == &back,
       "%s: later reloads find the replacement", mode);

    topScope = &config;
    dflTapeDir = test_tmpdir();
    tapeConfigLoadCbk(NULL);
    openDroppedArticleFile();
    basprintf(&path, "%s/innfeed-dropped.%c%06d", dflTapeDir,
              dynamic ? 'B' : 'A', (int) getpid());

    input.fd = endPointFd(ep); /* may not be fds[0] any more */
    input.events = POLLIN;
    prepareSleep(stop_when_read, 0, &input);
    setSigHandler(SIGHUP, SIG_IGN); /* the main loop needs the handler table */
    Run();
    delEndPoint(ep);
    close(fds[1]);

    closeDroppedArticleFile();
    file = fopen(path, "r");
    if (file != NULL) {
        records[fread(records, 1, sizeof(records) - 1, file)] = '\0';
        fclose(file);
    }
    is_int(0, host.artsToTape, "%s: no article for a closing peer", mode);
    is_int(1, active.artsToTape, "%s: article reaches the next peer", mode);
    is_int(1, back.artsToTape, "%s: article reaches the replacement", mode);
    is_string(dropped, records, "%s: only the closing peer is dropped", mode);

    /* Both connections must finish, in either order, before shutdown. */
    listenerHostGone(listener, &host);
    is_int(1, listenerHostGone(listener, &active),
           "%s: the restored peer uses one listener slot", mode);
    back.myTape = NULL;
    if (dynamic) {
        is_int(1, listenerHostGone(listener, &old),
               "removing the old host leaves the replacement");
        back.next = NULL;
        is_int(0, listenerHostGone(listener, &back),
               "the replacement finishes last");
    } else {
        is_int(1, listenerHostGone(listener, &back),
               "removing the replacement leaves the old host");
        is_int(0, listenerHostGone(listener, &old),
               "the old host finishes last");
    }
    gHostList = NULL;
    unlink(path);
    free(path);
    test_tmpdir_free(dflTapeDir);
    topScope = NULL;
    alarm(0);
}

int
main(void)
{
    char *config;

    plan(69);
    config = test_file_path("data/etc/inn.conf");
    if (config == NULL || !innconf_read(config))
        bail("cannot read test inn.conf");
    test_file_path_free(config);
    check_retries(-30, 1);
    check_retries(30, 1);
    check_retries(0, 3);
    check_full_queue(1);
    check_full_queue(0);
    check_last_deferred_article();
    check_close_empty_slots();
    check_idle_in_give_back(NO_ARTICLE);
    check_idle_in_give_back(QUEUED_ARTICLE);
    check_idle_in_give_back(PROCESSED_ARTICLE);
    check_idle_cancellation(true);
    check_idle_cancellation(false);
    check_nested_take_back(false, true);
    check_nested_take_back(false, false);
    check_nested_take_back(true, true);
    check_nested_take_back(true, false);
    message_handlers_notice(0);
    check_closing_peer(false);
    check_closing_peer(true);
    innconf_free(innconf);
    return 0;
}
