/* Verify feed readiness and the transition from TCP to implicit TLS. */

#define LIBTEST_NEW_FORMAT 1
#include "portable/system.h"
#include "portable/clock.h"
#include "portable/socket.h"

#include <signal.h>
#include <sys/wait.h>

#include "../../lib/feed.h"
#include "inn/innconf.h"
#include "inn/macros.h"
#include "tap/basic.h"

static void
test_readiness(void)
{
    int fd[2];
    fd_set reads, writes;
    struct timeval timeout = {0, 100000};
    char byte;

    if (pipe(fd) < 0 || write(fd[1], "x", 1) != 1)
        sysbail("cannot prepare pipe");
    FD_ZERO(&reads);
    FD_SET(fd[0], &reads);
    FD_ZERO(&writes);
    FD_SET(fd[1], &writes);
    is_int(2, feed_wait(fd[1] + 1, &reads, &writes, NULL, &timeout),
           "read and write ready together");
    ok(FD_ISSET(fd[0], &reads) && FD_ISSET(fd[1], &writes),
       "both descriptors returned");
    ok(feed_wait(fd[0] + 1, &reads, NULL, NULL, &timeout) == 1
           && FD_ISSET(fd[0], &reads)
           && feed_wait(fd[1] + 1, NULL, &writes, NULL, &timeout) == 1
           && FD_ISSET(fd[1], &writes),
       "NULL read or write set accepted");
    if (read(fd[0], &byte, 1) != 1)
        sysbail("cannot drain pipe");
    FD_ZERO(&writes);
    timeout.tv_usec = 10000;
    is_int(0, feed_wait(fd[1] + 1, &reads, &writes, NULL, &timeout),
           "empty pipe times out after removing write interest");
    feed_forget(fd[0]);
    feed_forget(fd[1]);
    close(fd[0]);
    close(fd[1]);
}

#if defined(HAVE_FEED_TLS) && defined(HAVE_UNIX_DOMAIN_SOCKETS)
/* Inspect the client verification result before releasing the session. */
#    include "../../lib/feed-tls.c"

/* Drive both halves in the same event loop.  Return the byte count of
   the first completed write, or zero if the transfer fails. */
static size_t
transfer(int from, int to, const char *message)
{
    size_t first = 0, sent = 0, received = 0, length = strlen(message);
    char data[4096];
    int n = (from > to ? from : to) + 1;

    while (sent < length || received < length) {
        struct timeval timeout = {1, 0};
        fd_set reads, writes;
        ssize_t count;

        FD_ZERO(&reads);
        FD_ZERO(&writes);
        if (sent < length)
            FD_SET(from, &writes);
        if (received < length)
            FD_SET(to, &reads);
        if (feed_wait(n, &reads, &writes, NULL, &timeout) < 0) {
            if (errno == EINTR)
                continue;
            sysbail("feed_wait failed");
        }
        if (FD_ISSET(to, &reads)) {
            count = feed_tls_read(to, data, sizeof(data));
            if (count <= 0 || (size_t) count > length - received
                || memcmp(data, message + received, count) != 0)
                return 0;
            received += count;
        }
        if (FD_ISSET(from, &writes)) {
            struct iovec iov[2];
            size_t left = length - sent;
            size_t half = left == 1 ? 1 : left / 2;

            /* Split even the short greeting across two buffers. */
            iov[0].iov_base = (char *) message + sent;
            iov[0].iov_len = half;
            iov[1].iov_base = (char *) message + sent + half;
            iov[1].iov_len = left - half;
            count = feed_tls_writev(from, iov, 2);
            if (count < 0 && errno == EAGAIN)
                continue;
            if (count <= 0 || (size_t) count > left)
                return 0;
            if (sent == 0)
                first = count;
            sent += count;
        }
    }
    return first;
}

static void
test_tls(const char *name, long expected)
{
    static const char greeting[] = "200 ready\r\n";
    int fd[2];
    char payload[70001];
    bool valid = (expected == X509_V_OK);
    size_t first, i;

    if (socketpair(AF_UNIX, SOCK_STREAM, 0, fd) < 0)
        sysbail("socketpair failed");
    if (!feed_tls_start(fd[0], NULL) || !feed_tls_start(fd[1], name))
        bail("cannot set up TLS");
    first = transfer(fd[0], fd[1], greeting);
    ok((first > 0) == valid, "greeting for %s", name);
    if (!valid) {
        is_int(expected, SSL_get_verify_result(sessions[fd[1]]->ssl),
               "certificate mismatch for %s", name);
    } else {
        is_int(sizeof(greeting) - 1, first,
               "both greeting buffers complete in one write for %s", name);
        /* Number each 8-byte block, so a repeated or skipped chunk fails
           the comparison. */
        for (i = 0; i + 8 < sizeof(payload); i += 8)
            snprintf(payload + i, 9, "%07lu\n", (unsigned long) i);
        ok(first > 0 && transfer(fd[1], fd[0], payload),
           "client sends multiple TLS records to %s", name);
    }
    feed_forget(fd[0]);
    feed_forget(fd[1]);
    ok(!feed_encrypted(fd[0]) && !feed_encrypted(fd[1]),
       "no session left on either descriptor");
    close(fd[0]);
    close(fd[1]);
}

/* Keep the SSL object long enough to inspect the shutdown decision.  In
   both cases the caller has yet to collect the write's byte count. */
static void
test_shutdown(bool drain)
{
    int fd[2];
    char data[] = "205 closing\r\n";
    struct iovec iov = {data, sizeof(data) - 1};
    SSL *ssl;

    if (socketpair(AF_UNIX, SOCK_STREAM, 0, fd) < 0)
        sysbail("socketpair failed");
    if (!feed_tls_start(fd[0], NULL) || !feed_tls_start(fd[1], "localhost")
        || !transfer(fd[0], fd[1], "200 ready\r\n"))
        bail("cannot set up TLS");
    ssl = sessions[fd[0]]->ssl;
    if (!SSL_up_ref(ssl))
        bail("cannot retain TLS session");
    if (feed_tls_writev(fd[0], &iov, 1) != -1 || errno != EAGAIN)
        bail("cannot queue final reply");
    if (drain) {
        fd_set reads, writes;
        struct timeval timeout = {1, 0};

        FD_ZERO(&reads);
        FD_ZERO(&writes);
        FD_SET(fd[0], &writes);
        if (feed_wait(fd[0] + 1, &reads, &writes, NULL, &timeout) != 1)
            bail("final reply did not drain");
    }
    feed_forget(fd[0]);
    is_int(drain, (SSL_get_shutdown(ssl) & SSL_SENT_SHUTDOWN) != 0,
           "close_notify with %s output", drain ? "drained" : "queued");
    SSL_free(ssl);
    feed_forget(fd[1]);
    close(fd[0]);
    close(fd[1]);
}

/* Distinguish an orderly TLS close_notify (EOF) from an abrupt close
   without it (EIO). */
static void
test_read_status(void)
{
    int fd[2];
    fd_set reads, writes;
    struct timeval timeout = {1, 0};
    char buf[64];
    ssize_t count;

    if (socketpair(AF_UNIX, SOCK_STREAM, 0, fd) < 0)
        sysbail("socketpair failed");
    if (!feed_tls_start(fd[0], NULL) || !feed_tls_start(fd[1], "localhost")
        || !transfer(fd[0], fd[1], "200 ready\r\n"))
        bail("cannot set up TLS");
    feed_forget(fd[0]);
    close(fd[0]);
    FD_ZERO(&reads);
    FD_ZERO(&writes);
    FD_SET(fd[1], &reads);
    if (feed_wait(fd[1] + 1, &reads, &writes, NULL, &timeout) != 1)
        bail("clean TLS EOF not reported");
    is_int(0, feed_tls_read(fd[1], buf, sizeof(buf)),
           "clean TLS close_notify returns EOF");
    feed_forget(fd[1]);
    close(fd[1]);

    if (socketpair(AF_UNIX, SOCK_STREAM, 0, fd) < 0)
        sysbail("socketpair failed");
    if (!feed_tls_start(fd[0], NULL) || !feed_tls_start(fd[1], "localhost")
        || !transfer(fd[0], fd[1], "200 ready\r\n"))
        bail("cannot set up TLS");
    if (shutdown(fd[0], SHUT_WR) < 0)
        sysbail("shutdown failed");
    FD_ZERO(&reads);
    FD_ZERO(&writes);
    FD_SET(fd[1], &reads);
    timeout.tv_sec = 1;
    timeout.tv_usec = 0;
    if (feed_wait(fd[1] + 1, &reads, &writes, NULL, &timeout) != 1)
        bail("abrupt TLS close not reported");
    errno = 0;
    count = feed_tls_read(fd[1], buf, sizeof(buf));
    ok(count < 0 && errno == EIO,
       "abrupt TLS close returns EIO instead of EOF");
    feed_forget(fd[0]);
    feed_forget(fd[1]);
    close(fd[0]);
    close(fd[1]);
}

/* Send a short record of the given size and then three times the 64 KiB
   input limit of the receiver.  Read in small steps only once the sender
   is blocked or done, so the limit stops reading in the middle of the
   stream, and all of it must arrive after reading resumes.  Where the
   limit falls in a record depends on the libevent buffer layout, so the
   caller varies the size of the first record. */
static bool
burst(int from, int to, size_t first)
{
    static char payload[3 * 65536 + 16384];
    size_t i, sent = 0, received = 0, length = first + 3 * 65536;
    char data[1000];
    bool reading = false;
    int status, n = (from > to ? from : to) + 1;

    for (i = 0; i < sizeof(payload); i++)
        payload[i] = (char) ('a' + i % 23);
    while (received < length) {
        struct timeval timeout = {1, 0};
        fd_set reads, writes;
        struct iovec iov;
        ssize_t count;

        if (sent == length)
            reading = true;
        if (!reading) {
            timeout.tv_sec = 0;
            timeout.tv_usec = 100000;
        }
        FD_ZERO(&reads);
        FD_ZERO(&writes);
        if (sent < length)
            FD_SET(from, &writes);
        if (reading)
            FD_SET(to, &reads);
        status = feed_wait(n, &reads, &writes, NULL, &timeout);
        if (status < 0 && errno == EINTR)
            continue;
        if (status == 0 && !reading) {
            reading = true;
            continue;
        }
        if (status <= 0) {
            diag("first record %lu: stalled after %lu of %lu bytes",
                 (unsigned long) first, (unsigned long) received,
                 (unsigned long) length);
            return false;
        }
        if (FD_ISSET(to, &reads)) {
            count = feed_tls_read(to, data, sizeof(data));
            if (count <= 0 || (size_t) count > length - received
                || memcmp(data, payload + received, count) != 0)
                return false;
            received += count;
        }
        if (FD_ISSET(from, &writes)) {
            iov.iov_base = payload + sent;
            iov.iov_len = sent == 0 ? first : length - sent;
            count = feed_tls_writev(from, &iov, 1);
            if (count < 0 && errno == EAGAIN)
                continue;
            if (count <= 0)
                return false;
            sent += count;
        }
    }
    return true;
}

static void
test_burst(void)
{
    int fd[2];
    size_t first;
    bool success = true;

    for (first = 100; success && first < 16384; first += 512) {
        if (socketpair(AF_UNIX, SOCK_STREAM, 0, fd) < 0)
            sysbail("socketpair failed");
        if (!feed_tls_start(fd[0], NULL)
            || !feed_tls_start(fd[1], "localhost"))
            bail("cannot set up TLS");
        success = transfer(fd[0], fd[1], "200 ready\r\n")
                  && burst(fd[1], fd[0], first);
        feed_forget(fd[0]);
        feed_forget(fd[1]);
        close(fd[0]);
        close(fd[1]);
    }
    ok(success, "a burst past the input limit arrives in small reads");
}

/* Hold the receiving session the way innd holds a channel: open, but
   above the range passed to feed_wait.  It must still stop reading at the
   input limit.  One read event may decrypt the end of one record and one
   more full record, so allow two records beyond the limit.  feed_tls_read
   returns only buffered input and never reads the socket, so draining it
   measures what the session buffered. */
static void
test_held(void)
{
    static char payload[1024 * 1024];
    int fd[2], held, sender, status;
    size_t i, sent = 0, buffered = 0;
    char data[4096];
    ssize_t count;
    bool intact = true;

    if (socketpair(AF_UNIX, SOCK_STREAM, 0, fd) < 0)
        sysbail("socketpair failed");
    if (!feed_tls_start(fd[0], NULL) || !feed_tls_start(fd[1], "localhost"))
        bail("cannot set up TLS");
    if (!transfer(fd[0], fd[1], "200 ready\r\n"))
        bail("cannot complete the TLS handshake");
    held = fd[0] > fd[1] ? fd[0] : fd[1];
    sender = fd[0] > fd[1] ? fd[1] : fd[0];
    for (i = 0; i < sizeof(payload); i++)
        payload[i] = (char) ('a' + i % 23);

    /* Send until the sender is blocked for a second or all is sent. */
    while (sent < sizeof(payload)) {
        struct timeval timeout = {1, 0};
        fd_set reads, writes;
        struct iovec iov;

        FD_ZERO(&reads);
        FD_ZERO(&writes);
        FD_SET(sender, &writes);
        status = feed_wait(sender + 1, &reads, &writes, NULL, &timeout);
        if (status < 0 && errno == EINTR)
            continue;
        if (status <= 0)
            break;
        iov.iov_base = payload + sent;
        iov.iov_len = sizeof(payload) - sent;
        count = feed_tls_writev(sender, &iov, 1);
        if (count < 0 && errno == EAGAIN)
            continue;
        if (count <= 0)
            bail("cannot send to the held session");
        sent += count;
    }
    while ((count = feed_tls_read(held, data, sizeof(data))) > 0) {
        if ((size_t) count > sent - buffered
            || memcmp(data, payload + buffered, count) != 0) {
            intact = false;
            break;
        }
        buffered += count;
    }
    if (!ok(intact && buffered >= 65536 && buffered <= 65536 + 2 * 16384,
            "a held session stops reading at the input limit"))
        diag("held session buffered %lu of %lu bytes sent",
             (unsigned long) buffered, (unsigned long) sent);
    feed_forget(fd[0]);
    feed_forget(fd[1]);
    close(fd[0]);
    close(fd[1]);
}

static char directory[] = "feed-test-XXXXXX";
static bool inside = false;

/* Remove the certificate directory also after bail or die, so a failed
   run leaves no files behind in the build tree. */
static void
cleanup(int success UNUSED, int primary)
{
    static const char *const files[] = {"certificate.conf", "certificate.log",
                                        "key.pem", "cert.pem"};
    size_t i;

    if (!primary || !inside)
        return;
    inside = false;
    for (i = 0; i < ARRAY_SIZE(files); i++)
        unlink(files[i]);
    if (chdir("..") == 0)
        rmdir(directory);
}

/* Create a self-signed certificate for localhost and 127.0.0.1 with its
   own configuration, so the default openssl.cnf is not needed.  Returns
   false if there is no openssl command. */
static bool
make_certificate(void)
{
    FILE *config;
    int status;

    config = fopen("certificate.conf", "w");
    if (config == NULL)
        sysbail("cannot create certificate.conf");
    fputs("[req]\n"
          "distinguished_name = subject\n"
          "prompt = no\n"
          "x509_extensions = extensions\n"
          "[subject]\n"
          "CN = localhost\n"
          "[extensions]\n"
          "subjectKeyIdentifier = hash\n"
          "authorityKeyIdentifier = keyid:always,issuer\n"
          "basicConstraints = critical,CA:true\n"
          "subjectAltName = DNS:localhost,IP:127.0.0.1\n",
          config);
    if (fclose(config) != 0)
        sysbail("cannot write certificate.conf");

    /* The feed TLS code refuses a key with world permissions.  LibreSSL
       creates the key with the inherited umask, OpenSSL 3 with 0600. */
    status = system("umask 077 && openssl req -new -x509 -newkey rsa:2048"
                    " -nodes -days 1 -config certificate.conf"
                    " -keyout key.pem -out cert.pem >certificate.log 2>&1");
    if (status != -1 && WIFEXITED(status) && WEXITSTATUS(status) == 127)
        return false;
    if (status != 0) {
        diag_file_add("certificate.log");
        bail("openssl req failed with status %d", status);
    }
    return true;
}
#endif

int
main(void)
{
    alarm(60);
    plan(31);
    test_readiness();
#ifdef HAVE_LIBEVENT
    {
        fd_set reads, writes;
        struct timeval timeout = {3, 0}, start;
        int status, saved;
        long elapsed;

        /* Save the result before printing it, so the time excludes the
           output.  A wait not cut to the one-second tick expires with 0,
           not EINTR, so no upper bound is needed that a loaded host could
           miss. */
        FD_ZERO(&reads);
        FD_ZERO(&writes);
        start = inn_deadline_now();
        errno = 0;
        status = feed_wait(0, &reads, &writes, NULL, &timeout);
        saved = errno;
        elapsed = (long) inn_elapsed_msec(start, inn_deadline_now());
        ok(status < 0 && saved == EINTR,
           "the signal check does not expire the innd idle timer");
        ok(elapsed > 900, "the signal check waits for its tick");
        timeout.tv_sec = 1;
        timeout.tv_usec = 500000;
        start = inn_deadline_now();
        errno = 0;
        status = feed_wait(0, &reads, &writes, NULL, &timeout);
        saved = errno;
        elapsed = (long) inn_elapsed_msec(start, inn_deadline_now());
        ok(status < 0 && saved == EINTR && elapsed > 900,
           "a wait of 1.5s also wakes for the signal check");
    }
#else
    skip_block(3, "built without libevent");
#endif
#if defined(HAVE_FEED_TLS) && defined(HAVE_UNIX_DOMAIN_SOCKETS)
    {
        static struct innconf config;

        signal(SIGPIPE, SIG_IGN);
        test_cleanup_register(cleanup);
        if (mkdtemp(directory) == NULL || chdir(directory) < 0)
            sysbail("cannot create certificate directory");
        inside = true;
        if (!make_certificate()) {
            skip_block(20, "openssl command unavailable");
        } else {
            innconf = &config;
            config.tlscertfile = config.tlscafile = (char *) "cert.pem";
            config.tlskeyfile = (char *) "key.pem";
            feed_tls_server();
            test_tls("localhost", X509_V_OK);
            test_tls("wrong.invalid", X509_V_ERR_HOSTNAME_MISMATCH);
            test_tls("127.0.0.1", X509_V_OK);
            test_tls("127.0.0.2", X509_V_ERR_IP_ADDRESS_MISMATCH);
            test_shutdown(false);
            test_shutdown(true);
            test_read_status();
            test_burst();
            test_held();
        }
        cleanup(1, 1);
    }
#else
    skip_block(20, "feed TLS or Unix sockets unavailable");
#endif
    feed_release();
    test_readiness();
    return 0;
}
