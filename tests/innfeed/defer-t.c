/* Check that clock adjustments do not move deferred article retries. */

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

/* Let send_delay seconds pass after the next reading, as while sending. */
static struct timeval
read_clock(void)
{
    struct timeval now = elapsed;

    elapsed.tv_sec += send_delay;
    send_delay = 0;
    return now;
}

/* Run the host's callback ourselves when the requested delay expires. */
static TimeoutId
record_sleep(EndpTCB callback, int seconds, void *data UNUSED)
{
    retry_callback = callback;
    retry_at = elapsed.tv_sec + seconds;
    return 1;
}

#define inn_deadline_now() read_clock()
#define prepareSleep       record_sleep
#include "../../innfeed/host.c"
#undef prepareSleep
#undef inn_deadline_now

/* The host and the connection each hold a reference to the article. */
static Article
defer_article(Host host, const char *id)
{
    Article article = newArticle("article", id);

    queueArticle(artTakeRef(article), &host->processed, &host->processedTail,
                 0);
    hostArticleDeferred(host, NULL, article);
    return article;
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
    first = defer_article(&host, "<first@example.org>");
    if (retry_callback == NULL)
        bail("no deferred article timer");
    elapsed.tv_sec = 2;
    PrivateTime += 2;
    second = defer_article(&host, "<second@example.org>");
    is_int(5, retry_at, "second deferral preserves the first deadline");

    /* Sending can take longer than the time left to the next retry. */
    elapsed.tv_sec = 5;
    PrivateTime += 3 + step;
    retry_at = 0;
    send_delay = delay;
    retry_callback(host.deferredId, &host);
    ok(host.backlog == 2 && host.queuedTail->article == first
           && host.deferLen == 1 && host.deferred != NULL
           && host.deferred->article == second,
       "only the first article is due after a %+d second step", step);
    is_int(delay > 2 ? 5 + delay : 7, retry_at,
           "retry respects its deadline after a %d second send", delay);

    elapsed.tv_sec = retry_at;
    PrivateTime += 2;
    if (host.deferredId != 0 && retry_at == elapsed.tv_sec)
        retry_callback(host.deferredId, &host);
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

int
main(void)
{
    char *config;

    plan(12);
    config = test_file_path("data/etc/inn.conf");
    if (config == NULL || !innconf_read(config))
        bail("cannot read test inn.conf");
    test_file_path_free(config);
    check_retries(-30, 1);
    check_retries(30, 1);
    check_retries(0, 3);
    innconf_free(innconf);
    return 0;
}
