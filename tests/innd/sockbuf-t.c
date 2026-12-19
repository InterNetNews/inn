/*
**  Test that innd leaves the socket buffers of remote peers to the kernel.
**
**  Setting SO_RCVBUF or SO_SNDBUF can disable automatic buffer tuning.
**  Pass an accepted loopback connection to NCcreate as a remote peer.
**  Both buffer sizes should stay the same.  Check that SO_KEEPALIVE is
**  set to verify that the remote peer setup ran.
*/

#include "portable/system.h"
#include "portable/socket.h"

#include "../../innd/innd.h"
#include "inn/innconf.h"
#include "inn/libinn.h"

#define LIBTEST_NEW_FORMAT 1
#include "tap/basic.h"

/* Return the value of an integer socket option. */
static int
socket_option(int fd, int option)
{
    int value = 0;
    socklen_t length = sizeof(value);

    if (getsockopt(fd, SOL_SOCKET, option, &value, &length) < 0)
        sysbail("cannot get socket option %d", option);
    return value;
}

int
main(void)
{
    struct sockaddr_in addr;
    socklen_t length;
    int listener, client, server, rcvbuf, sndbuf;
    CHANNEL *cp;

    if (access("../data/etc/inn.conf", F_OK) < 0)
        if (access("data/etc/inn.conf", F_OK) == 0)
            if (chdir("innd") != 0)
                sysbail("cannot cd to innd");
    if (!innconf_read("../data/etc/inn.conf"))
        bail("cannot read inn.conf");

    /* Connect to a listener on an ephemeral port of the loopback address. */
    alarm(10);
    listener = socket(AF_INET, SOCK_STREAM, 0);
    if (listener < 0)
        skip_all("IPv4 sockets are not available");
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(listener, (struct sockaddr *) &addr, sizeof(addr)) < 0
        || listen(listener, 1) < 0)
        skip_all("cannot listen on the IPv4 loopback address");
    length = sizeof(addr);
    if (getsockname(listener, (struct sockaddr *) &addr, &length) < 0)
        sysbail("cannot get listener address");
    client = socket(AF_INET, SOCK_STREAM, 0);
    if (client < 0)
        sysbail("cannot create client socket");
    if (connect(client, (struct sockaddr *) &addr, sizeof(addr)) < 0)
        sysbail("cannot connect to listener");
    server = accept(listener, NULL, NULL);
    if (server < 0)
        sysbail("cannot accept connection");
    alarm(0);
    if (!isvalidfd(server))
        skip_all("not enough free descriptors in the select range");
    CHANsetup(server + 1);

    plan(3);

    rcvbuf = socket_option(server, SO_RCVBUF);
    sndbuf = socket_option(server, SO_SNDBUF);
    cp = NCcreate(server, false, false);
    if (cp == NULL)
        bail("cannot create NNTP channel");
    is_int(rcvbuf, socket_option(server, SO_RCVBUF),
           "receive buffer of a remote peer is left to the kernel");
    is_int(sndbuf, socket_option(server, SO_SNDBUF),
           "send buffer of a remote peer is left to the kernel");
    ok(socket_option(server, SO_KEEPALIVE) != 0,
       "remote peer still gets SO_KEEPALIVE");

    CHANclose(cp, CHANname(cp));
    close(client);
    close(listener);
    return 0;
}
