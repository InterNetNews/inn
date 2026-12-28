/*
**  Test suite for the identd check of incoming peers in innd/rc.c.
**
**  innd/rc.c is included to reach the static peer list.  A peer for
**  127.0.0.1 is configured, and RCaccept() handles a client connected from
**  127.0.0.1.  When the peer requires an identd
**  identity that the check does not confirm (no ident server answers it on
**  127.0.0.1, or it answers another user) and noreader is set, the
**  connection must get a reject channel, not a feed channel.
*/

#include "../../innd/rc.c"

#include "fakeinnd.h"
#include "tap/basic.h"

static int listen_fd;
static struct sockaddr_in listen_addr;

/* Initialize innd enough to accept a connection on a listening channel. */
static void
initialize(void)
{
    socklen_t len;
    struct sockaddr_in *peer;

    if (access("../data/etc/inn.conf", F_OK) < 0)
        if (access("data/etc/inn.conf", F_OK) == 0)
            if (chdir("innd") != 0)
                sysdie("cannot cd to innd");
    if (!innconf_read("../data/etc/inn.conf"))
        exit(1);
    innconf->noreader = true;
    if (innconf->pathhost == NULL)
        innconf->pathhost = xstrdup("news.example.org");
    Log = fopen("/dev/null", "w");
    if (Log == NULL)
        sysdie("cannot open /dev/null");
    CHANsetup(test_channel_limit(32));
    gettimeofday(&Now, NULL);
    NCsetup();
    RemoteTimer = 0;

    listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (listen_fd < 0)
        sysbail("cannot create socket");
    memset(&listen_addr, 0, sizeof(listen_addr));
    listen_addr.sin_family = AF_INET;
    listen_addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    listen_addr.sin_port = 0;
    if (bind(listen_fd, (struct sockaddr *) &listen_addr, sizeof(listen_addr))
        < 0)
        sysbail("cannot bind to 127.0.0.1");
    if (listen(listen_fd, 5) < 0)
        sysbail("cannot listen");
    len = sizeof(listen_addr);
    if (getsockname(listen_fd, (struct sockaddr *) &listen_addr, &len) < 0)
        sysbail("cannot get socket name");

    RCnpeerlist = 1;
    RCpeerlist = xcalloc(RCnpeerlist, sizeof(REMOTEHOST));
    RCpeerlist[0].Label = xstrdup("feed");
    RCpeerlist[0].Name = xstrdup("127.0.0.1");
    RCpeerlist[0].Password = xstrdup("");
    RCpeerlist[0].Identd = xstrdup("");
    RCpeerlist[0].Streaming = true;
    peer = (struct sockaddr_in *) (void *) &RCpeerlist[0].Address;
    peer->sin_family = AF_INET;
    peer->sin_addr.s_addr = htonl(INADDR_LOOPBACK);
}

/* Connect a client to the listener, pass the accepted socket to RCaccept(),
   and return the client socket.  The innd channel is put in chanp. */
static int
connect_peer(CHANNEL **chanp)
{
    int fd, server;
    socklen_t len;
    struct sockaddr_storage remote;

    fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        sysbail("cannot create socket");
    if (connect(fd, (struct sockaddr *) &listen_addr, sizeof(listen_addr)) < 0)
        sysbail("cannot connect to 127.0.0.1");
    len = sizeof(remote);
    server = accept(listen_fd, (struct sockaddr *) &remote, &len);
    if (server < 0)
        sysbail("cannot accept client");
    RCaccept(server, &remote);
    *chanp = CHANfromdescriptor(server);
    return fd;
}

int
main(void)
{
    int fd;
    ssize_t n;
    char buf[256];
    CHANNEL *cp;

    test_init(10);
    initialize();
    message_handlers_notice(0);
    alarm(30);

    RemoteTimer = 60;
    RemoteTotal = 1;
    RemoteLimit = 1;
    /* A peer without identd is accepted as a feed. */
    fd = connect_peer(&cp);
    ok(1, cp != NULL);
    ok(2, cp != NULL && cp->Type == CTnntp);
    n = read(fd, buf, sizeof(buf) - 1);
    if (n < 0)
        n = 0;
    buf[n] = '\0';
    ok(3, strncmp(buf, "200 ", 4) == 0);
    close(fd);

    ok(4, remotetable[0].Expires == CHANtick() + RemoteTimer);

    Now.tv_sec += 3600;
    fd = connect_peer(&cp);
    ok(5, cp != NULL && cp->Type == CTreject
              && cp->Rejected == NNTP_FAIL_TERMINATING);
    close(fd);
    Now.tv_sec -= 3600;
    remotetable[0].Expires = CHANtick();
    fd = connect_peer(&cp);
    ok(6, cp != NULL && cp->Type == CTreject);
    close(fd);
    RemoteTimer = 0;

    /* A peer whose identd check fails is rejected when noreader is set. */
    free(RCpeerlist[0].Identd);
    RCpeerlist[0].Identd = xstrdup("innd-test-feed");
    fd = connect_peer(&cp);
    ok(7, cp != NULL);
    ok(8, cp != NULL && cp->Type == CTreject);
    ok(9, cp != NULL && cp->Rejected == NNTP_ERR_ACCESS);
    ok(10, cp != NULL && cp->Out.left >= 4
               && strncmp(&cp->Out.data[cp->Out.used], "502 ", 4) == 0);
    close(fd);

    return 0;
}
