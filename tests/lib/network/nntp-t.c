/* NNTP socket options must be set before the TCP handshake. */

#include "portable/system.h"
#include "portable/socket.h"

#include <fcntl.h>

#include "inn/fdflag.h"
#include "inn/innconf.h"
#include "inn/libinn.h"
#include "inn/network.h"

#define LIBTEST_NEW_FORMAT 1
#include "tap/basic.h"

static int rcvbuf, sndbuf;

static int
socket_option(int fd, int option)
{
    int value;
    socklen_t length = sizeof(value);

    if (getsockopt(fd, SOL_SOCKET, option, &value, &length) < 0)
        sysbail("cannot get socket option %d", option);
    return value;
}

/* Record the sizes at the system call, before the kernel can tune them. */
static int
record_listen(int fd, int backlog)
{
    rcvbuf = socket_option(fd, SO_RCVBUF);
    sndbuf = socket_option(fd, SO_SNDBUF);
    return listen(fd, backlog);
}

static int
record_connect(int fd, const struct sockaddr *addr, socklen_t len)
{
    rcvbuf = socket_option(fd, SO_RCVBUF);
    sndbuf = socket_option(fd, SO_SNDBUF);
    return connect(fd, addr, len);
}

#undef listen
#undef connect
#define listen  record_listen
#define connect record_connect
#include "../../../lib/network-innbind.c"
#undef connect
#undef listen

int
main(void)
{
    struct innconf config = {0};
    struct sockaddr_in addr;
    socklen_t length = sizeof(addr);
    int listener, reference, client, peer, rcv, snd;
    int recvsize = 8192, sendsize = 16384;
    int timeout;

    alarm(10);
    innconf = &config;
    listener = network_bind_ipv4(SOCK_STREAM, "127.0.0.1", 0);
    if (listener == INVALID_SOCKET)
        skip_all("cannot bind to the IPv4 loopback address");
    if (getsockname(listener, (struct sockaddr *) &addr, &length) < 0)
        sysbail("cannot get listener address");
    reference = socket(AF_INET, SOCK_STREAM, 0);
    if (reference < 0)
        sysbail("cannot create reference socket");
    if (!isvalidfd(reference))
        skip_all("not enough free descriptors in the select range");

    plan(11);
    rcv = socket_option(reference, SO_RCVBUF);
    snd = socket_option(reference, SO_SNDBUF);
    set_nntp_buffers(reference);
    is_int(rcv, socket_option(reference, SO_RCVBUF), "default receive buffer");
    is_int(snd, socket_option(reference, SO_SNDBUF), "default send buffer");

    /* Compare with a manually configured socket since kernels may adjust
       the requested values. */
    if (setsockopt(reference, SOL_SOCKET, SO_RCVBUF, &recvsize,
                   sizeof(recvsize))
        < 0)
        sysbail("cannot set reference receive buffer");
    config.nntprecvbuf = recvsize;
    if (network_nntp_listen(listener, 1) < 0)
        sysbail("cannot listen");
    is_int(socket_option(reference, SO_RCVBUF), rcvbuf,
           "receive size before listen");
    is_int(snd, sndbuf, "listen leaves the send buffer alone");

    /* Exercise the nonblocking connect used by innfeed. */
    if (setsockopt(reference, SOL_SOCKET, SO_SNDBUF, &sendsize,
                   sizeof(sendsize))
        < 0)
        sysbail("cannot set reference send buffer");
    config.nntprecvbuf = 0;
    config.nntpsendbuf = sendsize;
    client = network_client_create(AF_INET, SOCK_STREAM, NULL);
    if (client == INVALID_SOCKET || !fdflag_nonblocking(client, true))
        sysbail("cannot create nonblocking client");
    if (network_nntp_connect(client, (struct sockaddr *) &addr, length) < 0
        && socket_errno != EINPROGRESS)
        sysbail("cannot connect nonblocking client");
    is_int(rcv, rcvbuf, "connect leaves the receive buffer alone");
    is_int(socket_option(reference, SO_SNDBUF), sndbuf,
           "send size before connect");
    peer = accept(listener, NULL, NULL);
    if (peer < 0)
        sysbail("cannot accept connection");
    close(peer);
    close(client);

    /* Check both blocking and timed NNTP clients. */
    config.nntprecvbuf = recvsize;
    rcv = socket_option(reference, SO_RCVBUF);
    snd = socket_option(reference, SO_SNDBUF);
    close(reference);
    for (timeout = 0; timeout <= 1; timeout++) {
        rcvbuf = sndbuf = 0;
        client = network_nntp_connect_host("127.0.0.1", ntohs(addr.sin_port),
                                           timeout);
        if (client == INVALID_SOCKET)
            sysbail("cannot connect NNTP client");
        is_int(rcv, rcvbuf, "receive size before connect with timeout %d",
               timeout);
        is_int(snd, sndbuf, "send size before connect with timeout %d",
               timeout);
        if (timeout != 0) {
#ifdef O_NONBLOCK
            ok((fcntl(client, F_GETFL) & O_NONBLOCK) == 0,
               "timed client returns to blocking mode");
#else
            skip("O_NONBLOCK is unavailable");
#endif
        }
        peer = accept(listener, NULL, NULL);
        if (peer < 0)
            sysbail("cannot accept NNTP client");
        close(peer);
        close(client);
    }
    close(listener);
    innconf = NULL;
    alarm(0);
    return 0;
}
