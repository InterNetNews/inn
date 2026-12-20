/* Test deferred article retries, queue limits and batch shutdown. */

#define LIBTEST_NEW_FORMAT 1

#include "portable/system.h"
#include "portable/clock.h"

#include "inn/innconf.h"
#include "tap/basic.h"

#include "../../innfeed/endpoint.h"

static struct timeval elapsed;
static time_t send_delay;
static time_t retry_at;
static EndpTCB retry_callback;
static TimeoutId retry_id;
static size_t queue_space;
static unsigned int idle_calls;
static unsigned int articles_spooled;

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
#define cxnQueueArticle    fake_cxn_queue_article
#define cxnQueueSpace      fake_cxn_queue_space
#define delTape            fake_del_tape
#define getArticle         fake_get_article
#define listenerHostIsIdle fake_listener_host_is_idle
#define tapeTakeArticle    fake_tape_take_article
#include "../../innfeed/host.c"
#undef tapeTakeArticle
#undef listenerHostIsIdle
#undef getArticle
#undef delTape
#undef cxnQueueSpace
#undef cxnQueueArticle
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

int
main(void)
{
    char *config;

    plan(18);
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
    innconf_free(innconf);
    return 0;
}
