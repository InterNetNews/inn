/* Exercise both listening channels without exhausting system resources. */

#include "portable/system.h"
#include "portable/socket.h"

static int accept_error;

static int
fail_accept(int fd UNUSED, struct sockaddr *addr UNUSED, socklen_t *len UNUSED)
{
    errno = accept_error;
    return -1;
}

#undef accept
#define accept fail_accept
#include "../../innd/lc.c"
#include "../../innd/rc.c"
#undef accept

#define LIBTEST_NEW_FORMAT 1
#include "tap/basic.h"

static CHANNEL *listeners[4];
static bool serviced;
static unsigned int pending;
static int64_t start;

/* EOF keeps the descriptor readable, just like a queued connection. */
static int
ready_fd(void)
{
    int fds[2];

    if (pipe(fds) < 0)
        sysbail("pipe");
    close(fds[1]);
    return fds[0];
}

static CHANNEL *
ready_channel(int fd, enum channel_type type, innd_callback_func reader)
{
    CHANNEL *cp;

    cp = CHANcreate(fd, type, CSwaiting, reader, NULL);
    RCHANadd(cp);
    return cp;
}

static void
service(CHANNEL *cp)
{
    unsigned int i;

    for (i = 0; i < pending; i++) {
        ok(listeners[i]->HoldUntil != 0 && !CHANreading(listeners[i]),
           "control channel runs while listener %u is held", i);
    }
    serviced = true;
    CHANclose(cp, "other channel");
}

static void
retry(CHANNEL *cp)
{
    int64_t now = (int64_t) Now.tv_sec * 1000 + Now.tv_usec / 1000;

    /* Allow one millisecond for rounding the two clock readings. */
    ok(serviced && cp->HoldUntil == 0 && now - start >= 999
           && now - start < 3000,
       "listener on descriptor %d resumes after a one-second delay", cp->fd);
    CHANclose(cp, "listener");
    if (--pending == 0) {
        CHANshutdown();
        innconf_free(innconf);
        exit(0);
    }
}

int
main(void)
{
    char *config;
    CHANNEL *remote, *second;
    int fds[1 + ARRAY_SIZE(listeners)], high = -1;
    size_t i;

    /* Inherited descriptors can put the test pipes high in the table. */
    for (i = 0; i < ARRAY_SIZE(fds); i++) {
        fds[i] = ready_fd();
        if (fds[i] > high)
            high = fds[i];
    }
    if (!isvalidfd(high))
        skip_all("not enough free descriptors in the select range");
    plan(13);
    message_handlers_notice(0);
    alarm(10);
    config = test_file_path("data/etc/inn.conf");
    if (config == NULL || !innconf_read(config))
        bail("cannot read test inn.conf");
    test_file_path_free(config);
    CHANsetup(high + 1);
    TimeOut.tv_sec = 60;
    innconf->timer = 0;
    gettimeofday(&Now, NULL);

    ready_channel(fds[0], CTcontrol, service);
    listeners[0] = remote = ready_channel(fds[1], CTremconn, retry);
    RCchan = &remote;
    chanlimit = 1;
    accept_error = EAGAIN;
    RCreader(remote);
    ok(CHANreading(remote), "empty accept queue needs no delay");
    gettimeofday(&Now, NULL);
    start = (int64_t) Now.tv_sec * 1000 + Now.tv_usec / 1000;
    accept_error = EMFILE;
    RCreader(remote);
    ok(!CHANreading(remote), "process descriptor limit pauses listener");

    listeners[1] = remote = ready_channel(fds[2], CTremconn, retry);
    accept_error = ENOBUFS;
    RCreader(remote);
    ok(!CHANreading(remote), "socket buffer exhaustion pauses listener");

    listeners[2] = remote = ready_channel(fds[3], CTremconn, retry);
    accept_error = ENOMEM;
    RCreader(remote);
    ok(!CHANreading(remote), "memory exhaustion pauses listener");

    accept_error = ENFILE;
#ifdef HAVE_UNIX_DOMAIN_SOCKETS
    second = LCchan = ready_channel(fds[4], CTlocalconn, retry);
    LCreader(second);
#else
    second = ready_channel(fds[4], CTremconn, retry);
    RCchan = &second;
    RCreader(second);
#endif
    ok(!CHANreading(second), "system descriptor limit pauses listener");

    listeners[3] = second;
    /* Once the other channel closes, only the retry timer can wake us. */
    pending = 4;
    CHANreadloop();
}
