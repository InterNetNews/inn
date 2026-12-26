/*
 * Collect one batch of libevent notifications.  Dispatch is deliberately
 * left to the daemons: callbacks there may delete other ready channels.
 */

#include "portable/system.h"

#include <sys/stat.h>

#include "feed.h"
#include "inn/messages.h"

#ifdef HAVE_LIBEVENT
#    include "feed-internal.h"
#    include "inn/macros.h"

struct interest {
    struct event *event;
    short flags;
    short ready;
    bool file;
};

static struct interest slots[FD_SETSIZE];
static struct event_base *base;
static struct event *timer;
static int highest;

static void
ready(evutil_socket_t fd, short flags, void *data UNUSED)
{
    slots[fd].ready |= flags;
}

static void
expired(evutil_socket_t fd UNUSED, short flags UNUSED, void *data)
{
    bool *elapsed = data;

    *elapsed = true;
}

static void
initialize(void)
{
    struct event_config *config = event_config_new();

    /* Accept any descriptor that select would, which epoll does not. */
    if (config == NULL
        || event_config_require_features(config, EV_FEATURE_FDS) < 0)
        die("cannot configure libevent for file descriptors");
    base = event_base_new_with_config(config);
    event_config_free(config);
    if (base == NULL)
        die("no libevent backend supporting files and sockets");
}

#    ifdef HAVE_FEED_TLS
struct event_base *
feed_event_base(void)
{
    if (base == NULL)
        initialize();
    return base;
}
#    endif

void
feed_forget(int fd)
{
#    ifdef HAVE_FEED_TLS
    if (feed_encrypted(fd))
        feed_tls_free(fd);
#    endif
    if (fd >= 0 && fd < FD_SETSIZE) {
        if (slots[fd].event != NULL)
            event_free(slots[fd].event);
        memset(&slots[fd], 0, sizeof(slots[fd]));
    }
}

/* Free the event base right before exec or exit.  On BSD its kqueue
   descriptor is not close-on-exec and may be above the descriptors that
   innd closes before it re-executes itself without forking. */
void
feed_release(void)
{
    int fd;

    for (fd = 0; fd < FD_SETSIZE; fd++)
        feed_forget(fd);
    if (timer != NULL) {
        event_free(timer);
        timer = NULL;
    }
    highest = 0;
    if (base != NULL)
        event_base_free(base);
    base = NULL;
}

static void
subscribe(int fd, short flags)
{
    struct interest *slot = &slots[fd];
    struct stat st;

    slot->ready = 0;
    if (slot->flags == flags)
        return;
    feed_forget(fd);
    if (flags != 0) {
        /* Like select, report a regular file as always ready.  kqueue
           reports it readable only before end of file, so innfeed would
           not see EOF on a rotated funnel file. */
        if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode))
            slot->file = true;
        else {
            slot->event = event_new(base, fd, flags | EV_PERSIST, ready, NULL);
            if (slot->event == NULL || event_add(slot->event, NULL) < 0)
                die("cannot watch descriptor %d with libevent", fd);
        }
        slot->flags = flags;
    }
}

/* Report whether a descriptor below n has readiness for the caller. */
static bool
pending(int n)
{
    bool found = false;
    int fd;

    for (fd = 0; fd < n; fd++) {
#    ifdef HAVE_FEED_TLS
        if (feed_encrypted(fd))
            slots[fd].ready = feed_tls_ready(fd, slots[fd].flags);
#    endif
        if (slots[fd].ready != 0)
            found = true;
    }
    return found;
}

/*
 * Keep the existing signal handlers.  Libevent retries interrupted system
 * calls internally, so bound the interval before returning to check flags.
 * Neither a signal check nor internal TLS progress is an application
 * timeout.  Only the caller's own deadline may return zero.
 *
 * A round may end after internal callbacks only, such as the deferred
 * release of a freed TLS session.  FreeBSD and NetBSD kevent() then skip
 * ready descriptors if a queued delete for a closed descriptor failed.
 * Wait again until a descriptor is ready or the timer fires.
 */
int
feed_wait(int n, fd_set *reads, fd_set *writes, fd_set *except,
          struct timeval *timeout)
{
    const struct timeval tick = {1, 0};
    static bool elapsed;
    bool limited;
    int fd, status, count = 0, mode = EVLOOP_ONCE;

    if (base == NULL)
        initialize();
    if (n < 0 || n > FD_SETSIZE)
        die("invalid descriptor count %d", n);
    for (fd = 0; fd < n; fd++) {
        short flags = 0;

        if (reads != NULL && FD_ISSET(fd, reads))
            flags |= EV_READ;
        if (writes != NULL && FD_ISSET(fd, writes))
            flags |= EV_WRITE;
#    ifdef HAVE_FEED_TLS
        if (feed_encrypted(fd)) {
            slots[fd].flags = flags;
            if (feed_tls_ready(fd, flags) != 0)
                mode |= EVLOOP_NONBLOCK;
            continue;
        }
#    endif
        subscribe(fd, flags);
        if (slots[fd].file) {
            slots[fd].ready = flags;
            mode |= EVLOOP_NONBLOCK;
        }
    }
    /* A held channel may lose all interest while retaining its socket.
       Only the owner may release its TLS session. */
    for (; fd < highest; fd++)
        if (!feed_encrypted(fd))
            subscribe(fd, 0);
    highest = n;

    /* Socket errors are delivered as read/write readiness.  NNTP does
       not use TCP out-of-band data. */
    if (except != NULL)
        FD_ZERO(except);
    limited = timeout == NULL || timeout->tv_sec > 1
              || (timeout->tv_sec == 1 && timeout->tv_usec > 0);
    elapsed = false;
    if (timer == NULL)
        timer = evtimer_new(base, expired, &elapsed);
    if (timer == NULL || evtimer_add(timer, limited ? &tick : timeout) < 0)
        die("cannot set libevent timer");
    do {
        status = event_base_loop(base, mode);
        if (status < 0)
            sysdie("libevent dispatch failed");
    } while (!pending(n) && !elapsed && !(mode & EVLOOP_NONBLOCK));
    evtimer_del(timer);

    for (fd = 0; fd < n; fd++) {
        if (reads != NULL) {
            if (slots[fd].ready & EV_READ)
                count++;
            else
                FD_CLR(fd, reads);
        }
        if (writes != NULL) {
            if (slots[fd].ready & EV_WRITE)
                count++;
            else
                FD_CLR(fd, writes);
        }
    }
    if (count == 0 && (!elapsed || limited)) {
        errno = EINTR;
        return -1;
    }
    return count;
}
#endif
