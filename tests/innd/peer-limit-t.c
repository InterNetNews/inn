/* Incoming peer admission and hold times.  Pass socket pairs and peer
   addresses to the same handler used after accept(), without using a port. */

#include "portable/system.h"
#include "portable/socket.h"
#include <sys/wait.h>
#ifdef HAVE_SYS_SELECT_H
#    include <sys/select.h>
#endif

#include "../../innd/innd.h"
#include "fakeinnd.h"
#include "inn/innconf.h"
#include "inn/libinn.h"
#define LIBTEST_NEW_FORMAT 1
#include "tap/basic.h"

struct peer {
    int server;
    int client;
};

void *peer_limit_test_realloc(void *, size_t, const char *, int);

/* Give arrays grown by rc.c a nonzero guard.  The old unmatched-peer path
   reads Skip from one REMOTEHOST past the array, so this makes that bug fail
   deterministically without depending on allocator contents. */
void *
peer_limit_test_realloc(void *p, size_t size, const char *file, int line)
{
    unsigned char *guarded;

    guarded = x_realloc(p, size + 1024, file, line);
    memset(guarded + size, 1, 1024);
    return guarded;
}

static void
configure(const char *file, int hold, int resume_limit)
{
    char *sample = test_file_path("../samples/incoming.conf");
    FILE *in, *out;
    int ch;

    if (sample == NULL || (in = fopen(sample, "r")) == NULL)
        bail("cannot read sample incoming.conf");
    out = fopen(file, "w");

    if (out == NULL)
        sysbail("open %s", file);
    while ((ch = getc(in)) != EOF)
        putc(ch, out);
    if (ferror(in) || fclose(in) != 0)
        sysbail("read %s", sample);
    test_file_path_free(sample);
    fprintf(out,
            "group encrypted {\n require-tls: true\n"
            " peer secure {\n hostname: 192.0.2.6\n }\n}\n"
            "peer shared {\n hostname: \"192.0.2.1, 192.0.2.2\"\n"
            " max-connections: 2\n}\n"
            "peer handoff {\n hostname: 192.0.2.3\n max-connections: 1\n"
            " hold-time: %d\n}\n"
            "peer resume {\n hostname: 192.0.2.5\n max-connections: %d\n"
            " hold-time: 60\n}\n"
            "peer idle {\n hostname: 192.0.2.4\n max-connections: 1\n"
            " hold-time: 1\n}\n"
            "group mixed {\n"
            " peer settled {\n hostname: 192.0.2.7\n require-tls: true\n }\n"
            " require-tls: false\n"
            " peer later {\n hostname: 192.0.2.8\n }\n}\n",
            hold, resume_limit);
    if (fclose(out) != 0)
        sysbail("close %s", file);
    RCreadlist();
}

/* A duplicate stops parsing before the last peer.  RCnolimit returns true
   for that peer (unlimited by default) and false for an unknown address. */
static bool
read_last_peer(const char *file, const char *settings)
{
    CHANNEL cp = {.Type = CTany};
    struct sockaddr_in *sin = (struct sockaddr_in *) (void *) &cp.Address;
    FILE *out = fopen(file, "w");

    if (out == NULL)
        sysbail("open %s", file);
    fprintf(out, "%s\npeer last {\n hostname: 192.0.2.9\n}\n", settings);
    if (fclose(out) != 0)
        sysbail("close %s", file);
    RCreadlist();
    sin->sin_family = AF_INET;
    if (inet_pton(AF_INET, "192.0.2.9", &sin->sin_addr) != 1)
        bail("bad test address");
    return RCnolimit(&cp);
}

static void
test_key_scope(const char *file)
{
    ok(read_last_peer(file, "group inner {\n require-tls: true\n}\n"
                            "require-tls: false"),
       "a group key can be set afterwards at top level");
    ok(read_last_peer(file, "group outer {\n"
                            " group first {\n xbatch: true\n }\n"
                            " group second {\n xbatch: false\n }\n"
                            " xbatch: true\n}"),
       "sibling groups and their parent track keys independently");
    ok(!read_last_peer(file, "require-tls: true\n"
                             "group inner {\n xbatch: false\n}\n"
                             "require-tls: false"),
       "a nested group does not hide a duplicate at top level");
    ok(!read_last_peer(file, "group outer {\n require-tls: true\n"
                             " peer inner {\n hostname: 192.0.2.10\n }\n"
                             " require-tls: false\n}"),
       "a peer does not hide a duplicate in its group");
}

static struct peer
connect_peer(const char *address)
{
    struct sockaddr_storage remote = {0};
    struct sockaddr_in *sin = (struct sockaddr_in *) (void *) &remote;
    struct peer peer;
    int fds[2];

    sin->sin_family = AF_INET;
    if (inet_pton(AF_INET, address, &sin->sin_addr) != 1)
        bail("bad test address %s", address);
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) < 0)
        sysbail("socketpair");
    if (CHANfromdescriptor(fds[0]) == NULL || !isvalidfd(fds[1]))
        bail("not enough free descriptors in the select range");
    peer.server = fds[0];
    peer.client = fds[1];
    gettimeofday(&Now, NULL);
    RCaccept(peer.server, &remote);
    return peer;
}

static bool
readable(int fd, long milliseconds)
{
    fd_set set;
    struct timeval tv;
    int n;

    FD_ZERO(&set);
    FD_SET(fd, &set);
    tv.tv_sec = milliseconds / 1000;
    tv.tv_usec = (milliseconds % 1000) * 1000;
    n = select(fd + 1, &set, NULL, NULL, &tv);
    if (n < 0)
        sysbail("select");
    return n == 1;
}

/* Return true when the complete reply begins with the expected text.
   An empty expectation checks for EOF. The process alarm bounds all reads. */
static bool
reply(int fd, const char *expected)
{
    char line[SMBUF];
    size_t i;
    ssize_t n;

    if (!readable(fd, 5000))
        return false;
    for (i = 0; i < sizeof(line) - 1; i++) {
        n = read(fd, &line[i], 1);
        if (n == 0)
            return i == 0 && expected[0] == '\0';
        if (n < 0)
            return false;
        if (line[i] == '\n')
            break;
    }
    line[i] = '\0';
    return expected[0] != '\0'
           && strncmp(line, expected, strlen(expected)) == 0;
}

static void
disconnect_peer(struct peer peer)
{
    CHANclose(CHANfromdescriptor(peer.server), "peer-limit test");
    close(peer.client);
}

/* Inspect the same paused state reported by ctlinnd name, synchronously
   after each close. Descriptor order does not matter. */
static int
held_count(const struct peer *peers, size_t count)
{
    int held = 0;
    size_t i;

    for (i = 0; i < count; i++) {
        CHANNEL *cp = CHANfromdescriptor(peers[i].server);
        if (cp->Type != CTnntp || cp->State != CSgetcmd)
            return -1; /* A closed or refused connection cannot take a slot. */
        if (cp->HoldUntil != 0)
            held++;
    }
    return held;
}

static void
test_one_slot(const char *file)
{
    struct peer active[2], waiters[4];
    size_t i;

    configure(file, 1, 2);
    for (i = 0; i < ARRAY_SIZE(active); i++)
        active[i] = connect_peer("192.0.2.5");
    for (i = 0; i < ARRAY_SIZE(waiters); i++)
        waiters[i] = connect_peer("192.0.2.5");

    is_int(4, held_count(waiters, ARRAY_SIZE(waiters)),
           "four waiters share two occupied slots");
    disconnect_peer(active[0]);
    is_int(3, held_count(waiters, ARRAY_SIZE(waiters)),
           "first close admits exactly one waiter");
    disconnect_peer(active[1]);
    is_int(2, held_count(waiters, ARRAY_SIZE(waiters)),
           "second close admits one more waiter");

    for (i = 0; i < ARRAY_SIZE(waiters); i++)
        disconnect_peer(waiters[i]);
}

static void
test_lowered_limit(const char *file)
{
    struct peer active[3], waiter;
    size_t i;

    configure(file, 1, 3);
    for (i = 0; i < ARRAY_SIZE(active); i++)
        active[i] = connect_peer("192.0.2.5");
    is_int(0, held_count(active, ARRAY_SIZE(active)),
           "three connections admitted under the old limit");

    configure(file, 1, 1);
    waiter = connect_peer("192.0.2.5");
    is_int(1, held_count(&waiter, 1), "new connection held after reload");
    disconnect_peer(active[0]);
    is_int(1, held_count(&waiter, 1),
           "two active connections exceed the new limit");
    disconnect_peer(active[1]);
    is_int(1, held_count(&waiter, 1),
           "one active connection fills the new limit");
    disconnect_peer(active[2]);
    is_int(0, held_count(&waiter, 1),
           "last close admits the waiter under the new limit");
    disconnect_peer(waiter);
}

/* Exercise the actual sample's ME entry and inherited limit. */
static void
test_sample(void)
{
    struct peer peers[9];
    CHANNEL *last;
    bool admitted = true;
    size_t i;

    for (i = 0; i < ARRAY_SIZE(peers); i++)
        peers[i] = connect_peer("127.0.0.1");
    for (i = 0; i < ARRAY_SIZE(peers) - 1; i++)
        if (!reply(peers[i].client, "200 "))
            admitted = false;
    ok(admitted, "sample admits eight connections");
    last = CHANfromdescriptor(peers[8].server);
    if (last->State == CSwritegoodbye)
        WCHANflush(last);
#ifdef HAVE_UNIX_DOMAIN_SOCKETS
    ok(reply(peers[8].client, "400 You are limited to 8 connections"),
       "sample applies its limit to ME");
#else
    ok(reply(peers[8].client, "200 "),
       "built-in IPv4 loopback peer is unlimited");
#endif
    for (i = 0; i < ARRAY_SIZE(peers); i++)
        disconnect_peer(peers[i]);
}

/* An unlisted peer accepted by -a has no RCpeerlist entry. */
static void
test_any_incoming(void)
{
    struct peer peer;

    AnyIncoming = true;
    peer = connect_peer("198.51.100.1");
    ok(reply(peer.client, "200 "), "-a admits an unlisted peer");
    disconnect_peer(peer);
    AnyIncoming = false;
}

static void
command(int fd)
{
    static const char request[] = "MODE STREAM\r\n";
    if (xwrite(fd, request, sizeof(request) - 1) < 0)
        sysbail("write MODE STREAM");
}

int
main(void)
{
    enum {
        PLAINTEXT,
        FIRST,
        ALIAS,
        REFUSED,
        ACTIVE,
        OLD,
        NEXT,
        LIVE,
        WAITING,
        IDLE,
        EARLIER,
        LAST,
        MIXED,
        COUNT
    };
    struct peer peer[COUNT];
    char *config, *file;
    char dir[] = "peer-limit.XXXXXX";
    int i, status;
    pid_t child;
    struct timeval start, end;
    bool expired;

    plan(36);
    message_handlers_notice(0);
    alarm(30);
    config = test_file_path("data/etc/inn.conf");
    if (config == NULL || !innconf_read(config))
        bail("cannot read test inn.conf");
    test_file_path_free(config);
    if (mkdtemp(dir) == NULL)
        sysbail("mkdtemp");
    free(innconf->pathetc);
    innconf->pathetc = xstrdup(dir);
    file = concatpath(dir, "incoming.conf");
    fdreserve(4);
    Log = fopen("/dev/null", "w");
    if (Log == NULL)
        sysbail("open /dev/null");
    CHANsetup(test_channel_limit(64));
    gettimeofday(&Now, NULL);
    NCsetup();
    TimeOut.tv_sec = 60;
    test_key_scope(file);
    test_one_slot(file);
    test_lowered_limit(file);
    configure(file, 1, 1);
    test_sample();
    test_any_incoming();

    peer[PLAINTEXT] = connect_peer("192.0.2.6");
    peer[FIRST] = connect_peer("192.0.2.1");
    peer[ALIAS] = connect_peer("192.0.2.2");
    peer[REFUSED] = connect_peer("192.0.2.2");
    peer[ACTIVE] = connect_peer("192.0.2.3");
    peer[OLD] = connect_peer("192.0.2.3");
    peer[LIVE] = connect_peer("192.0.2.5");
    peer[WAITING] = connect_peer("192.0.2.5");
    peer[IDLE] = connect_peer("192.0.2.4");
    peer[EARLIER] = connect_peer("192.0.2.4");
    peer[MIXED] = connect_peer("192.0.2.8");
    /* Defer dispatch until OLD and EARLIER are due. NEXT gets the longer
       hold from the reload. LAST starts its own one-second hold afterward. */
    configure(file, 60, 1);
    sleep(2);
    peer[NEXT] = connect_peer("192.0.2.3");
    CHANclose(CHANfromdescriptor(peer[ACTIVE].server), "handoff");
    gettimeofday(&start, NULL);
    peer[LAST] = connect_peer("192.0.2.4");
    unlink(file);
    rmdir(dir);
    free(file);

    child = fork();
    if (child < 0)
        sysbail("fork");
    if (child == 0) {
        alarm(25);
        for (i = 0; i < COUNT; i++)
            close(peer[i].client);
        CHANreadloop();
    }
    /* Only the child may hold the server ends while we observe EOF. */
    CHANshutdown();
    ok(reply(peer[PLAINTEXT].client, "502 "),
       "inherited require-tls refuses a plaintext connection");
    ok(reply(peer[FIRST].client, "200 "), "first connection admitted");
    ok(reply(peer[ALIAS].client, "200 "), "second address shares the peer");
    ok(reply(peer[REFUSED].client, "400 You are limited to 2 connections"),
       "third connection gets the configured refusal");
    ok(reply(peer[ACTIVE].client, "200 "), "another peer has its own slot");
    ok(reply(peer[OLD].client, "200 "), "held connection gets a greeting");
    ok(reply(peer[NEXT].client, "200 "), "later waiter gets a greeting");
    ok(reply(peer[LIVE].client, "200 "), "peer admitted before waiting peer");
    ok(reply(peer[WAITING].client, "200 "), "waiting peer greeted");
    ok(reply(peer[IDLE].client, "200 "), "idle peer admitted");
    ok(reply(peer[EARLIER].client, "200 "), "first idle waiter greeted");
    ok(reply(peer[LAST].client, "200 "), "highest descriptor gets a greeting");
    ok(reply(peer[MIXED].client, "200 "),
       "group require-tls after a peer that set it is not a duplicate");

    /* Leave all peers idle while waiting for the deadline. */
    ok(reply(peer[EARLIER].client, ""), "first idle waiter expires");
    expired = reply(peer[LAST].client, "");
    gettimeofday(&end, NULL);
    ok(expired
           && (end.tv_sec - start.tv_sec) * 1000
                      + (end.tv_usec - start.tv_usec) / 1000
                  >= 999,
       "second idle waiter expires on its own deadline");
    command(peer[IDLE].client);
    ok(reply(peer[IDLE].client, "203 "),
       "original connection retains its slot");
    ok(reply(peer[OLD].client, ""), "handoff skips an overdue waiter");
    command(peer[NEXT].client);
    ok(reply(peer[NEXT].client, "203 "),
       "eligible waiter resumes after close");

    command(peer[WAITING].client);
    ok(!readable(peer[WAITING].client, 100), "no commands served while held");
    close(peer[LIVE].client);
    peer[LIVE].client = -1;
    ok(reply(peer[WAITING].client, "203 "),
       "pending command served when slot opens");

    kill(child, SIGTERM);
    if (waitpid(child, &status, 0) != child)
        sysbail("waitpid");
    ok(WIFSIGNALED(status) && WTERMSIG(status) == SIGTERM,
       "server was still running after the dialogues");
    for (i = 0; i < COUNT; i++)
        if (peer[i].client >= 0)
            close(peer[i].client);
    RCclose();
    free(NCgreeting);
    fclose(Log);
    innconf_free(innconf);
    return 0;
}
