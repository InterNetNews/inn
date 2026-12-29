/* Test suite for innfeed's peer address list and its ownership. */

#define LIBTEST_NEW_FORMAT 1

#include "portable/system.h"

#include "portable/clock.h"
#include "portable/socket.h"
#include <assert.h>
#include <ctype.h>
#include <errno.h>
#include <float.h>
#include <limits.h>
#include <math.h>
#include <netdb.h>
#include <sys/param.h>
#include <syslog.h>

#include "inn/innconf.h"
#include "inn/libinn.h"
#include "inn/messages.h"
#include "inn/network.h"
#include "tap/basic.h"

#include "../../innfeed/article.h"
#include "../../innfeed/buffer.h"
#include "../../innfeed/configfile.h"
#include "../../innfeed/connection.h"
#include "../../innfeed/endpoint.h"
#include "../../innfeed/host.h"
#include "../../innfeed/innfeed.h"
#include "../../innfeed/innlistener.h"
#include "../../innfeed/tape.h"

static struct timeval elapsed;

#ifdef HAVE_INET6

static bool ipv4Only;
static bool lookup_failed;

/* The resolver answer: an IPv4 address first, then an IPv6 address. */
static int
fake_getaddrinfo(const char *node UNUSED, const char *service,
                 const struct addrinfo *hints UNUSED, struct addrinfo **res)
{
    struct addrinfo *v4, *v6;
    struct sockaddr_in *sin;
    struct sockaddr_in6 *sin6;

    if (lookup_failed)
        return EAI_AGAIN;
    sin = xcalloc(1, sizeof(*sin));
    sin->sin_family = AF_INET;
    sin->sin_port = htons(atoi(service));
    sin->sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sin6 = xcalloc(1, sizeof(*sin6));
    sin6->sin6_family = AF_INET6;
    sin6->sin6_port = htons(atoi(service));
    sin6->sin6_addr = in6addr_loopback;

    v4 = xcalloc(1, sizeof(*v4));
    v4->ai_family = AF_INET;
    v4->ai_socktype = SOCK_STREAM;
    v4->ai_addrlen = sizeof(*sin);
    v4->ai_addr = (struct sockaddr *) sin;
    if (ipv4Only) {
        free(sin6);
    } else {
        v6 = xcalloc(1, sizeof(*v6));
        v6->ai_family = AF_INET6;
        v6->ai_socktype = SOCK_STREAM;
        v6->ai_addrlen = sizeof(*sin6);
        v6->ai_addr = (struct sockaddr *) sin6;
        v4->ai_next = v6;
    }
    *res = v4;
    return 0;
}

static void
fake_freeaddrinfo(struct addrinfo *ai)
{
    struct addrinfo *next;

    for (; ai != NULL; ai = next) {
        next = ai->ai_next;
        free(ai->ai_addr);
        free(ai);
    }
}

/* The current backing allocation of the address list, as seen right after a
   lookup, and what happened to it.  A free() of a pointer inside it (not its
   start) is counted and not passed on, so the test reports it instead of
   corrupting the allocator. */
static uintptr_t watched;
static size_t watchedSize;
static unsigned int baseFrees;
static unsigned int duplicateFrees;
static unsigned int interiorFrees;
static uintptr_t lastBase;

static void
track_free(void *ptr)
{
    uintptr_t p = (uintptr_t) ptr;

    if (watched != 0 && p == watched) {
        baseFrees++;
        lastBase = watched;
        watched = 0;
    } else if (lastBase != 0 && p == lastBase) {
        duplicateFrees++;
        if (watched == 0)
            return;
    } else if (watched != 0 && p > watched && p - watched < watchedSize) {
        interiorFrees++;
        return;
    }
    free(ptr);
}

#endif /* HAVE_INET6 */

#ifdef HAVE_INET6
#    undef getaddrinfo
#    undef freeaddrinfo
#    define getaddrinfo  fake_getaddrinfo
#    define freeaddrinfo fake_freeaddrinfo
#    define free         track_free
#endif

#define inn_deadline_now() elapsed
#include "../../innfeed/host.c"
#undef inn_deadline_now

#ifdef HAVE_INET6
#    undef free
#    undef freeaddrinfo
#    undef getaddrinfo
#endif

static long checkpointSeconds, globalSeconds;

/* Save durations from host checkpoint and global messages. */
static void __attribute__((__format__(printf, 2, 0)))
capture_stats(size_t len UNUSED, const char *format, va_list args,
              int error UNUSED)
{
    va_list copy;

    va_copy(copy, args);
    if (strstr(format, "checkpoint seconds") != NULL) {
        (void) va_arg(copy, const char *);
        checkpointSeconds = va_arg(copy, long);
    } else if (strstr(format, "global seconds") != NULL) {
        (void) va_arg(copy, const char *);
        globalSeconds = va_arg(copy, long);
    }
    va_end(copy);
}

/* Check host statistics and their reset interval across wall clock steps. */
static void
check_stats(void)
{
    struct host_param_s params = {0};
    struct host_s host = {0};
    char peer[] = "stats";

    params.peerName = peer;
    host.params = &params;
    host.artsOffered = 1;
    PrivateTime = 10000;
    elapsed.tv_sec = 10;
    host.firstConnectTime = PrivateTime;
    host.firstConnectElapsed = elapsed.tv_sec;
    host.connectTime = PrivateTime;
    host.connectElapsed = elapsed.tv_sec;
    host.connectElapsed_checkpoint = elapsed.tv_sec;
    statsResetPeriod = 100;
    gHostList = &host;
    message_handlers_notice(1, capture_stats);

    PrivateTime += 3600;
    elapsed.tv_sec = 15;
    hostLogStats(&host, false);
    is_int(5, checkpointSeconds, "host checkpoint uses the elapsed clock");
    is_int(1, host.artsOffered, "wall step does not reset host statistics");
    gHostStats();
    is_int(5, globalSeconds, "peer lifetime uses the elapsed clock");

    PrivateTime -= 7200;
    elapsed.tv_sec = 110;
    hostLogStats(&host, false);
    is_int(0, host.artsOffered, "elapsed interval resets host statistics");
    gHostList = NULL;
    message_handlers_notice(1, message_log_stderr);
}

/* Print the status of a host refused with the given text and return the
   first line, the one with the refusal text. */
static void
print_status(Host host, bool html, char *line, size_t size)
{
    FILE *fp;

    fp = tmpfile();
    if (fp == NULL)
        sysbail("cannot create temporary file");
    genHtml = html;
    hostPrintStatus(host, fp);
    genHtml = false;
    rewind(fp);
    if (fgets(line, size, fp) == NULL)
        line[0] = '\0';
    fclose(fp);
}

/* Check that a peer's refusal text is escaped in the HTML status file. */
static void
check_status(void)
{
    struct host_param_s params = {0};
    struct host_s host = {0};
    char peer[] = "status";
    char ipname[] = "status.example";
    char reason[] = "<b>busy</b> & full";
    char line[256];

    params.peerName = peer;
    params.ipName = ipname;
    host.params = &params;
    host.blockedReason = reason;

    print_status(&host, false, line, sizeof(line));
    is_string("status  (remote status: ``<b>busy</b> & full'')\n", line,
              "text status file shows the refusal text unchanged");
    print_status(&host, true, line, sizeof(line));
    is_string("<strong id=\"status\">status</strong>  (remote status: "
              "``&lt;b&gt;busy&lt;/b&gt; &amp; full'')\n",
              line, "HTML status file escapes the refusal text");
}

#ifndef HAVE_INET6

int
main(void)
{
    plan(6);
    check_stats();
    check_status();
    return 0;
}

#else

/* Look up the addresses again, remember the new backing allocation, and
   compact the list the way a successful IPv6 connection does. */
static void
lookup_and_compact(Host host)
{
    struct sockaddr *addr;

    host->nextIpLookup = 0;
    addr = hostIpAddr(host);
    ok(addr != NULL && addr->sa_family == AF_INET,
       "lookup returns IPv4 first");
    watched = (uintptr_t) addr;
    watchedSize = 2 * sizeof(struct sockaddr_storage);

    /* The IPv4 attempt fails, the IPv6 one succeeds. */
    hostIpFailed(host);
    addr = hostIpAddr(host);
    ok(addr != NULL && addr->sa_family == AF_INET6, "next address is IPv6");
    hostDeleteIpv4Addr(host);
    ok(host->ipAddrs[0] != NULL && host->ipAddrs[1] == NULL
           && host->ipAddrs[0]->sa_family == AF_INET6,
       "IPv4 address removed from the list");
}

int
main(void)
{
    HostParams params = xcalloc(1, sizeof(*params));
    struct sockaddr *addr;
    struct sockaddr_storage tried;
    Host host;
    unsigned int savedBaseFrees;
    unsigned int savedInteriorFrees;

    plan(25);
    check_stats();
    check_status();
    message_handlers_warn(1, message_log_stderr);

    params->ipName = xstrdup("dual.example");
    params->peerName = xstrdup("dual");
    params->portNum = 119;
    host = xcalloc(1, sizeof(*host));
    host->params = params;
    gHostList = host;
    gHostCount = 1;
    dnsExpPeriod = 60;

    /* A wall clock step must not expire a cached answer. */
    elapsed.tv_sec = 10;
    PrivateTime = 10000;
    lookup_and_compact(host);
    elapsed.tv_sec += 59;
    PrivateTime += 3600;
    addr = hostIpAddr(host);
    ok(addr != NULL && addr->sa_family == AF_INET6,
       "clock step leaves the compacted address list in use");

    /* Expire at the original deadline despite a backward wall step. */
    PrivateTime -= 7200;
    elapsed.tv_sec++;
    hostIpAddr(host);
    is_int(0, interiorFrees, "refresh frees no interior address pointer");
    is_int(1, baseFrees, "refresh frees the old address storage");
    ok(host->ipAddrs[0] != NULL && host->ipAddrs[0]->sa_family == AF_INET,
       "refresh restores the IPv4 address");
    is_int(0, duplicateFrees, "refresh frees its address storage once");

    /* Reload just the port.  Keep the connection array empty. */
    elapsed.tv_sec++;
    lastBase = 0;
    host->params->absMaxConnections = 1;
    host->maxConnections = 1;
    params = xcalloc(1, sizeof(*params));
    params->ipName = xstrdup("dual.example");
    params->peerName = xstrdup("dual");
    params->portNum = 1119;
    hostReconfigure(host, params);
    lookup_failed = true;
    dnsRetPeriod = 5;
    message_handlers_warn(0);
    ok(hostIpAddr(host) == NULL, "a failed lookup cannot return the old port");
    lookup_failed = false;
    elapsed.tv_sec += dnsRetPeriod;
    addr = hostIpAddr(host);
    ok(addr != NULL && addr->sa_family == AF_INET
           && ((struct sockaddr_in *) (void *) addr)->sin_port == htons(1119),
       "changing the port refreshes the cached addresses immediately");
    is_int(elapsed.tv_sec + dnsExpPeriod, host->nextIpLookup,
           "the replacement has a full cache lifetime");

    /* Refresh after all addresses were removed from an IPv4-only answer. */
    ipv4Only = true;
    host->nextIpLookup = 0;
    addr = hostIpAddr(host);
    watched = (uintptr_t) addr;
    watchedSize = sizeof(struct sockaddr_storage);
    hostDeleteIpv4Addr(host);
    ok(host->ipAddrs[0] == NULL, "IPv4-only list can be emptied");
    savedBaseFrees = baseFrees;
    host->nextIpLookup = 0;
    addr = hostIpAddr(host);
    ok(addr != NULL && addr->sa_family == AF_INET,
       "empty address list can be refreshed");
    is_int(savedBaseFrees + 1, baseFrees,
           "refresh frees storage for an empty address list");
    ipv4Only = false;

    /* Two connections that failed on the same address move on once, not
       back to it. */
    host->nextIpLookup = 0;
    addr = hostIpAddr(host);
    if (addr == NULL || addr->sa_family != AF_INET)
        bail("lookup did not return IPv4 first");
    memcpy(&tried, addr, sizeof(struct sockaddr_in));
    hostAddrFailed(host, (struct sockaddr *) &tried,
                   sizeof(struct sockaddr_in));
    hostAddrFailed(host, (struct sockaddr *) &tried,
                   sizeof(struct sockaddr_in));
    addr = hostIpAddr(host);
    ok(addr != NULL && addr->sa_family == AF_INET6,
       "two failures on one address move on once");

    /* Disposal of the host after the list was compacted. */
    lookup_and_compact(host);
    savedBaseFrees = baseFrees;
    savedInteriorFrees = interiorFrees;
    delHost(host);
    ok(interiorFrees == savedInteriorFrees && baseFrees == savedBaseFrees + 1,
       "delHost frees the address storage, not an interior pointer");

    return 0;
}

#endif /* HAVE_INET6 */
