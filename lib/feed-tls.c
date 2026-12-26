/* Translate buffered TLS progress to the existing feed I/O contract. */

#include "portable/system.h"

#ifdef HAVE_FEED_TLS
#    include "feed-internal.h"
#    include "inn/macros.h"
#    include "inn/messages.h"
#    include "inn/xmalloc.h"
#    include <event2/buffer.h>
#    include <event2/bufferevent.h>
#    include <event2/bufferevent_ssl.h>
#    include <event2/bufferevent_struct.h>
#    include <openssl/err.h>
#    include <openssl/ssl.h>
#    include <openssl/x509.h>

/* LibreSSL only reports the decrypted data. */
#    ifndef HAVE_SSL_HAS_PENDING
#        define SSL_has_pending(ssl) (SSL_pending(ssl) > 0)
#    endif

enum session_state {
    FEED_HANDSHAKE,
    FEED_CONNECTED,
    FEED_EOF,
    FEED_FAILED
};

struct session {
    struct bufferevent *bev;
    struct event *deadline;
    SSL *ssl;
    size_t pending;
    enum session_state state;
};

/* Stop reading from the peer while this much input waits for the caller. */
#    define INPUT_LIMIT 65536

static struct session *sessions[FD_SETSIZE];

bool
feed_encrypted(int fd)
{
    return fd >= 0 && fd < FD_SETSIZE && sessions[fd] != NULL;
}

static void
finish(struct session *s, enum session_state state)
{
    s->state = state;
    evtimer_del(s->deadline);
    bufferevent_disable(s->bev, EV_READ | EV_WRITE);
}

static bool
finished(const struct session *s)
{
    return s->state == FEED_EOF || s->state == FEED_FAILED;
}

static void
handshake_timeout(evutil_socket_t fd UNUSED, short flags UNUSED, void *data)
{
    struct session *s = data;

    warn("feed TLS handshake timed out on fd %d", bufferevent_getfd(s->bev));
    finish(s, FEED_FAILED);
}

/* Stop reading from the peer once the input reaches the limit.  This runs
   for every session, also one held outside the range the caller passes to
   feed_wait.  On a readable socket, libevent calls it after draining the
   record OpenSSL decrypted.  When a read waited for a write, libevent calls
   it after reading part of the record, and the rest stays inside OpenSSL,
   where no socket event reports it.  A read high watermark would stop
   inside a record every time.  feed_tls_ready resumes reading and
   dispatches a read for data left in OpenSSL. */
static void
arrived(struct bufferevent *bev, void *data UNUSED)
{
    if (evbuffer_get_length(bufferevent_get_input(bev)) >= INPUT_LIMIT)
        bufferevent_disable(bev, EV_READ);
}

static void
state_changed(struct bufferevent *bev, short flags, void *data)
{
    struct session *s = data;
    unsigned long error;

    if (flags & BEV_EVENT_CONNECTED) {
        if (finished(s))
            return;
        s->state = FEED_CONNECTED;
        evtimer_del(s->deadline);
    } else if (flags & (BEV_EVENT_ERROR | BEV_EVENT_EOF | BEV_EVENT_TIMEOUT)) {
        error = bufferevent_get_openssl_error(bev);
        while (bufferevent_get_openssl_error(bev) != 0)
            continue;
        ERR_clear_error();
        if (finished(s))
            return;
        /* Answer an orderly peer shutdown when the owner frees the
           session.  A close during the handshake is a failed connection. */
        if (s->state == FEED_CONNECTED && error == 0
            && !(flags & (BEV_EVENT_ERROR | BEV_EVENT_TIMEOUT))) {
            finish(s, FEED_EOF);
            return;
        }
        if (error != 0 || s->state == FEED_HANDSHAKE) {
            long verify = SSL_get_verify_result(s->ssl);
            const char *reason = "connection closed";

            /* Libevent can return an SSL_get_error classification when
               the OpenSSL error queue is empty. */
            if (verify != X509_V_OK)
                reason = X509_verify_cert_error_string(verify);
            else if (error == SSL_ERROR_SYSCALL)
                reason = "connection closed or socket I/O failed";
            else if (error != 0)
                reason = ERR_error_string(error, NULL);
            warn("feed TLS failure on fd %d: %s", bufferevent_getfd(bev),
                 reason);
        }
        finish(s, FEED_FAILED);
    }
}

/* The channel or endpoint owns the descriptor.  Do not set
   BEV_OPT_CLOSE_ON_FREE, which would close it behind the caller's back. */
void
feed_tls_free(int fd)
{
    struct session *s = sessions[fd];
    bool notify;

    if (s == NULL)
        return;
    sessions[fd] = NULL;
    if (s->deadline != NULL)
        event_free(s->deadline);
    /* A pending write may already have drained before the caller collects
       its byte count.  Do not report a clean close if we discard output. */
    notify = s->state == FEED_EOF
             || (s->state == FEED_CONNECTED
                 && evbuffer_get_length(bufferevent_get_output(s->bev)) == 0);
    if (s->bev != NULL)
        bufferevent_free(s->bev);
    if (notify) {
        SSL_shutdown(s->ssl);
        ERR_clear_error();
    }
    SSL_free(s->ssl);
    free(s);
}

bool
feed_tls_start(int fd, const char *peer)
{
    const struct timeval limit = {30, 0};
    struct event_base *base = feed_event_base();
    struct session *s;

    if (fd < 0 || fd >= FD_SETSIZE || feed_encrypted(fd)
        || evutil_make_socket_nonblocking(fd) < 0)
        return false;
    feed_forget(fd);
    s = sessions[fd] = xcalloc(1, sizeof(*s));
    s->state = FEED_HANDSHAKE;
    ERR_clear_error();
    s->ssl = feed_tls_session(peer);
    if (s->ssl == NULL)
        goto fail;
    s->bev = bufferevent_openssl_socket_new(
        base, fd, s->ssl,
        peer == NULL ? BUFFEREVENT_SSL_ACCEPTING : BUFFEREVENT_SSL_CONNECTING,
        0);
    if (s->bev == NULL)
        goto fail;
    s->deadline = evtimer_new(base, handshake_timeout, s);
    if (s->deadline == NULL || evtimer_add(s->deadline, &limit) < 0)
        goto fail;
    bufferevent_setcb(s->bev, arrived, NULL, state_changed, s);
    if (bufferevent_enable(s->bev, EV_READ | EV_WRITE) < 0)
        goto fail;
    return true;

fail:
    warn("cannot start feed TLS on fd %d: %s", fd, feed_tls_error());
    feed_tls_free(fd);
    return false;
}

short
feed_tls_ready(int fd, short interest)
{
    struct session *s = sessions[fd];
    short flags = 0;
    size_t input;

    if (finished(s))
        return interest;
    if (s->state == FEED_HANDSHAKE)
        return 0;

    /* Resume reading once the caller has consumed input below the limit
       at which arrived stopped it.  Enabling only waits for the socket, so
       activate the read event if OpenSSL still holds decrypted or buffered
       data: libevent then reads it as on a readable socket. */
    input = evbuffer_get_length(bufferevent_get_input(s->bev));
    if (input < INPUT_LIMIT && !(bufferevent_get_enabled(s->bev) & EV_READ)) {
        bufferevent_enable(s->bev, EV_READ);
        if (SSL_has_pending(s->ssl))
            event_active(&s->bev->ev_read, EV_READ, 1);
    }
    if (input > 0)
        flags |= EV_READ;
    if (evbuffer_get_length(bufferevent_get_output(s->bev)) == 0)
        flags |= EV_WRITE;
    return flags & interest;
}

ssize_t
feed_tls_read(int fd, void *buf, size_t size)
{
    struct session *s = sessions[fd];
    size_t n = bufferevent_read(s->bev, buf, size);

    if (n > 0)
        return n;
    if (s->state == FEED_EOF)
        return 0;
    if (s->state == FEED_FAILED) {
        errno = EIO;
        return -1;
    }
    errno = EAGAIN;
    return -1;
}

/* Queue up to one record from the buffers and charge the caller only once
   it has drained.  This keeps write completion, timeouts and retry
   ownership with the original code. */
ssize_t
feed_tls_writev(int fd, const struct iovec *iov, int count)
{
    struct session *s = sessions[fd];
    size_t chunk, size = 0;
    int i;

    for (i = 0; i < count; i++)
        size += iov[i].iov_len;
    if (finished(s) || s->pending > size) {
        errno = EPIPE;
        return -1;
    }
    if (s->pending != 0) {
        if (evbuffer_get_length(bufferevent_get_output(s->bev)) == 0) {
            size = s->pending;
            s->pending = 0;
            return size;
        }
    } else if (s->state == FEED_CONNECTED) {
        for (i = 0; i < count && s->pending < 16384; i++) {
            chunk = iov[i].iov_len;
            if (chunk > 16384 - s->pending)
                chunk = 16384 - s->pending;
            if (bufferevent_write(s->bev, iov[i].iov_base, chunk) < 0
                || finished(s)) {
                if (!finished(s))
                    finish(s, FEED_FAILED);
                errno = EPIPE;
                return -1;
            }
            s->pending += chunk;
        }
    }
    errno = EAGAIN;
    return -1;
}
#endif
