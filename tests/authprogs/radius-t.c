/* Tests for the radius authenticator.

   rad_auth() runs against a fake RADIUS server built into stubs of the socket
   calls, and against a stub of getentropy(); no network is used.  The tests
   check that forged and malformed replies are discarded, that requests are
   built with checked attribute lengths, that identifiers and Request
   Authenticators come from getentropy(), that Message-Authenticator
   attributes are sent and checked, that a flood of discarded packets gives a
   bounded number of warnings, and that a server whose request cannot be built
   is skipped without failing the others.  Each server is contacted from its
   configured local address.  The replies are built here with the MD5
   functions of libinn, without the helpers of the program. */

#include "portable/system.h"
#include "portable/clock.h"
#include "portable/socket.h"
#include <errno.h>
#include <netdb.h>
#if HAVE_SYS_SELECT_H
#    include <sys/select.h>
#endif

#include "inn/fdflag.h"

static bool fake_nonblocking(socket_type, bool);
static struct hostent *fake_gethostbyname(const char *);
static int fake_socket(int, int, int);
static int fake_bind(int, const struct sockaddr *, socklen_t);
static ssize_t fake_sendto(int, const void *, size_t, int,
                           const struct sockaddr *, socklen_t);
static int fake_select(int, fd_set *, fd_set *, fd_set *, struct timeval *);
static ssize_t fake_recvfrom(int, void *, size_t, int, struct sockaddr *,
                             socklen_t *);
static int fake_getentropy(void *, size_t);
static int fake_close(int);

/* main() of radius, renamed so that this test can have its own. */
int radius_program_main(int, char *[]);

static struct timeval tick, wall;

/* Exercise both receive errors in the private copy of radius.c even on
   systems where they normally have the same value. */
#if EWOULDBLOCK == EAGAIN
#    undef EWOULDBLOCK
#    define EWOULDBLOCK (-1)
#endif

#undef gettimeofday
#define gettimeofday(tv, tz) (*(tv) = wall)
#define inn_deadline_now()   tick
#define fdflag_nonblocking   fake_nonblocking
#undef getentropy
#undef gethostbyname
#define gethostbyname fake_gethostbyname
#define socket        fake_socket
#define bind          fake_bind
#define sendto        fake_sendto
#define select        fake_select
#define recvfrom      fake_recvfrom
#define getentropy    fake_getentropy
#define close         fake_close
#define main          radius_program_main
#include "../../authprogs/radius.c"
#undef fdflag_nonblocking
#undef inn_deadline_now
#undef gettimeofday
#undef gethostbyname
#undef socket
#undef bind
#undef sendto
#undef select
#undef recvfrom
#undef getentropy
#undef close
#undef main

#define LIBTEST_NEW_FORMAT 1
#include "tap/basic.h"
#include "tap/process.h"

/* RADIUS values used by the fake server (RFC 2865 and RFC 3579). */
#define T_ACCEPT     2
#define T_REJECT     3
#define T_CHALLENGE  11
#define T_USER_NAME  1
#define T_PASSWORD   2
#define T_NAS_IP     4
#define T_REPLY_MSG  18
#define T_MA         80
#define T_HEADER_LEN 20

#define T_MAX_SENDS  6
#define T_MAX_QUEUE  32
#define T_PACKET     4096

/* What the fake server answers to a request. */
enum t_reply {
    R_NONE,
    R_ACCEPT,        /* Access-Accept without Message-Authenticator */
    R_ACCEPT_MA,     /* Access-Accept with Message-Authenticator */
    R_REJECT_MA,     /* Access-Reject with Message-Authenticator */
    R_CHALLENGE,     /* Access-Challenge with Message-Authenticator */
    R_PADDED,        /* authenticated Access-Accept followed by padding */
    R_WRONG_ID,      /* forged accept: another identifier */
    R_WRONG_AUTH,    /* forged accept: wrong Response Authenticator */
    R_BAD_MA,        /* forged accept: wrong Message-Authenticator */
    R_TWO_MA,        /* two Message-Authenticators, first one valid */
    R_TWO_MA_LAST,   /* two Message-Authenticators, last one valid */
    R_SHORT_MA,      /* accept with a 17-octet Message-Authenticator */
    R_ATTR_ZERO,     /* accept with an attribute of length 0 */
    R_ATTR_OVERRUN,  /* accept with an attribute longer than the packet */
    R_ATTR_TRAILING, /* accept with a lone octet after the attributes */
    R_LENGTH_LONG,   /* Length exceeds the received size */
    R_LENGTH_MAX,    /* Length exceeds even the receive buffer */
    R_LENGTH_SHORT,  /* Length less than the header size */
    R_TRUNCATED,     /* incomplete header */
    R_OTHER_CODE,    /* unexpected reply code */
    R_OTHER_HOST,    /* reply from another IP address */
    R_OTHER_PORT     /* reply from another UDP port */
};

static char t_secret[] = "test-secret";
static char t_backup_secret[130];
static char t_host[] = "127.0.0.1";
static char t_host2[] = "127.0.0.2";

static struct {
    unsigned char packet[T_PACKET];
    size_t length;
    unsigned short port;
    struct in_addr local;
    int socket;
} sent[T_MAX_SENDS];
static unsigned int nsent, lookups, sends_at_lookup;
static enum t_reply script[T_MAX_SENDS][2];

/* Replies queued after the first request, before those of the script. */
static enum t_reply flood_kind;
static unsigned int flood_count;

static struct {
    unsigned char packet[T_PACKET];
    size_t length;
    enum t_reply kind;
} queue[T_MAX_QUEUE];
static unsigned int nqueued, nreceived;
static struct sockaddr_in t_server, t_bound[T_MAX_SENDS];
static int socket_base, nsockets;
static bool socket_open[T_MAX_SENDS];
static bool nonblocking[T_MAX_SENDS];
static bool nonblocking_fail, bind_fail, interrupt_send;
static unsigned short failed_port;
static struct timeval last_timeout;
static bool first_timed_out;

static bool interrupt_select;
static int recv_error;
static unsigned int random_calls, random_fail, socket_closes;
static unsigned char random_log[64];
static size_t random_used;
static unsigned int random_counter;

/* Warnings of the program. */
static unsigned int warn_count, sends_at_warning;
static char last_warn[256];


/*
**  MD5 helpers of the test, on top of libinn.
*/
static void
t_md5_two(const void *a, size_t alen, const void *b, size_t blen,
          unsigned char *digest)
{
    struct md5_context context;

    md5_init(&context);
    md5_update(&context, a, alen);
    md5_update(&context, b, blen);
    md5_final(&context);
    memcpy(digest, context.digest, MD5_DIGESTSIZE);
}

/* HMAC-MD5 (RFC 2104). */
static void
t_hmac_md5(const char *key, const unsigned char *data, size_t len,
           unsigned char *digest)
{
    unsigned char pad[64], inner[MD5_DIGESTSIZE];
    size_t i, keylen = strlen(key);

    memset(pad, 0, sizeof(pad));
    if (keylen > sizeof(pad))
        md5_hash((const unsigned char *) key, keylen, pad);
    else
        memcpy(pad, key, keylen);
    for (i = 0; i < sizeof(pad); i++)
        pad[i] ^= 0x36;
    t_md5_two(pad, sizeof(pad), data, len, inner);
    for (i = 0; i < sizeof(pad); i++)
        pad[i] ^= 0x36 ^ 0x5c;
    t_md5_two(pad, sizeof(pad), inner, sizeof(inner), digest);
}


/*
**  The fake server: builds the reply of the given kind to a request.
**  Returns the number of octets to deliver.
*/
static size_t
t_build_reply(enum t_reply kind, const unsigned char *req, unsigned char *p)
{
    const char *secret =
        ntohs(t_server.sin_port) == 1813 ? t_backup_secret : t_secret;
    size_t n = T_HEADER_LEN, ma = 0;
    unsigned char digest[MD5_DIGESTSIZE];

    memset(p, 0, T_PACKET);
    if (kind == R_REJECT_MA)
        p[0] = T_REJECT;
    else if (kind == R_CHALLENGE)
        p[0] = T_CHALLENGE;
    else if (kind == R_OTHER_CODE)
        p[0] = 5; /* Accounting-Response */
    else
        p[0] = T_ACCEPT;
    p[1] = req[1];
    if (kind == R_WRONG_ID)
        p[1] ^= 0x5a;
    memcpy(p + 4, req + 4, 16);
    switch (kind) {
    case R_ACCEPT_MA:
    case R_REJECT_MA:
    case R_CHALLENGE:
    case R_PADDED:
    case R_WRONG_ID:
    case R_WRONG_AUTH:
    case R_OTHER_CODE:
    case R_OTHER_HOST:
    case R_OTHER_PORT:
    case R_BAD_MA:
    case R_TWO_MA:
    case R_TWO_MA_LAST:
        p[n] = T_MA;
        p[n + 1] = 18;
        ma = n + 2;
        n += 18;
        if (kind == R_TWO_MA || kind == R_TWO_MA_LAST) {
            if (kind == R_TWO_MA_LAST)
                ma = n + 2;
            p[n] = T_MA;
            p[n + 1] = 18;
            n += 18;
        }
        break;
    case R_SHORT_MA:
        p[n] = T_MA;
        p[n + 1] = 17;
        n += 17;
        break;
    case R_ATTR_ZERO:
        p[n] = T_REPLY_MSG;
        p[n + 1] = 0;
        n += 2;
        break;
    case R_ATTR_OVERRUN:
        p[n] = T_REPLY_MSG;
        p[n + 1] = 10;
        p[n + 2] = 'x';
        p[n + 3] = 'y';
        n += 4;
        break;
    case R_ATTR_TRAILING:
        p[n] = T_REPLY_MSG;
        p[n + 1] = 3;
        p[n + 2] = 'x';
        p[n + 3] = T_REPLY_MSG;
        n += 4;
        break;
    case R_LENGTH_LONG:
        p[3] = T_HEADER_LEN + 1;
        return n;
    case R_LENGTH_MAX:
        p[2] = p[3] = 0xff;
        return n;
    case R_LENGTH_SHORT:
        p[3] = 10;
        return n;
    case R_TRUNCATED:
        return 3;
    default:
        break;
    }
    p[2] = (unsigned char) ((n >> 8) & 0xff);
    p[3] = (unsigned char) (n & 0xff);

    /* Message-Authenticator: HMAC-MD5 of the reply with the Request
       Authenticator and the attribute value zeroed (RFC 3579, 3.2). */
    if (ma != 0) {
        t_hmac_md5(secret, p, n, digest);
        memcpy(p + ma, digest, MD5_DIGESTSIZE);
        if (kind == R_BAD_MA)
            p[ma] ^= 1;
    }

    /* Response Authenticator (RFC 2865, section 3). */
    t_md5_two(p, n, secret, strlen(secret), digest);
    memcpy(p + 4, digest, MD5_DIGESTSIZE);
    if (kind == R_WRONG_AUTH)
        p[4] ^= 1;

    if (kind == R_PADDED) {
        memset(p + n, 0xff, 3);
        n += 3;
    }
    return n;
}


/*
**  Stubs of the system calls used by rad_auth().
*/
/* All other addresses in the test are numeric. */
static struct hostent *
fake_gethostbyname(const char *host)
{
    if (strcmp(host, "missing.invalid") != 0)
        bail("unexpected host lookup");
    lookups++;
    sends_at_lookup = nsent;
    return NULL;
}

static int
fake_socket(int domain UNUSED, int type UNUSED, int protocol UNUSED)
{
    if (nsockets >= T_MAX_SENDS)
        bail("too many sockets");
    socket_open[nsockets] = true;
    return socket_base + nsockets++;
}

static bool
fake_nonblocking(socket_type fd, bool flag)
{
    if (fd < socket_base || fd >= socket_base + nsockets)
        bail("unexpected socket for nonblocking mode");
    if (nonblocking_fail && fd == socket_base) {
        errno = EIO;
        return false;
    }
    nonblocking[fd - socket_base] = flag;
    return true;
}

static int
fake_bind(int fd, const struct sockaddr *address, socklen_t length)
{
    if (fd < socket_base || fd >= socket_base + nsockets
        || length != sizeof(*t_bound))
        bail("unexpected bind");
    if (bind_fail && fd == socket_base) {
        errno = EADDRNOTAVAIL;
        return -1;
    }
    memcpy(&t_bound[fd - socket_base], address, length);
    return 0;
}

static ssize_t
fake_sendto(int fd, const void *buffer, size_t length, int flags UNUSED,
            const struct sockaddr *address, socklen_t address_length)
{
    unsigned int i;

    if (fd < socket_base || fd >= socket_base + nsockets
        || nsent >= T_MAX_SENDS || length > T_PACKET || length < T_HEADER_LEN
        || address_length != sizeof(t_server))
        bail("unexpected send");
    memcpy(&t_server, address, sizeof(t_server));
    if (interrupt_send) {
        interrupt_send = false;
        errno = EINTR;
        return -1;
    }
    if (ntohs(t_server.sin_port) == failed_port) {
        errno = ENETUNREACH;
        return -1;
    }
    memcpy(sent[nsent].packet, buffer, length);
    sent[nsent].length = length;
    sent[nsent].socket = fd;
    sent[nsent].local = t_bound[fd - socket_base].sin_addr;
    sent[nsent].port = ntohs(t_server.sin_port);
    if (nsent == 0) {
        if (nqueued + flood_count > T_MAX_QUEUE)
            bail("too many queued replies");
        for (i = 0; i < flood_count; i++) {
            queue[nqueued].length =
                t_build_reply(flood_kind, buffer, queue[nqueued].packet);
            nqueued++;
        }
    }
    for (i = 0; i < 2; i++) {
        if (script[nsent][i] == R_NONE)
            continue;
        if (nqueued >= T_MAX_QUEUE)
            bail("too many queued replies");
        queue[nqueued].kind = script[nsent][i];
        queue[nqueued].length =
            t_build_reply(script[nsent][i], buffer, queue[nqueued].packet);
        nqueued++;
    }
    nsent++;
    return (ssize_t) length;
}

static int
fake_select(int nfds UNUSED, fd_set *r UNUSED, fd_set *w UNUSED,
            fd_set *e UNUSED, struct timeval *timeout)
{
    bool ready = nreceived < nqueued;

    if (interrupt_select) {
        interrupt_select = false;
        /* 750 ms pass while the wall clock steps back 30 seconds. */
        tick = (struct timeval) {11, 250000};
        wall = (struct timeval) {971, 250000};
        errno = EINTR;
        return -1;
    }
    /* Keep the result and timeout of the last wait before a retry. */
    if (nsent == 1) {
        last_timeout = *timeout;
        first_timed_out = !ready;
    }
    return ready ? 1 : 0;
}

static ssize_t
fake_recvfrom(int fd, void *buffer, size_t length, int flags UNUSED,
              struct sockaddr *source, socklen_t *source_length)
{
    struct sockaddr_in from = t_server;
    size_t n;

    if (nsent == 0 || fd != sent[nsent - 1].socket || nreceived >= nqueued
        || *source_length < sizeof(t_server))
        bail("unexpected receive");
    if (recv_error != 0) {
        tick.tv_sec++;
        errno = recv_error;
        recv_error = 0;
        return -1;
    }
    n = queue[nreceived].length;
    if (n > length)
        n = length;
    memcpy(buffer, queue[nreceived].packet, n);
    if (queue[nreceived].kind == R_OTHER_HOST)
        from.sin_addr.s_addr = htonl(0x7f000002);
    if (queue[nreceived].kind == R_OTHER_PORT)
        from.sin_port = htons(1813);
    memcpy(source, &from, sizeof(from));
    *source_length = sizeof(from);
    nreceived++;
    return (ssize_t) n;
}

/* Record exactly the bytes returned to the caller. */
static int
fake_getentropy(void *buffer, size_t length)
{
    unsigned char *p = buffer;
    size_t i;

    if (++random_calls == random_fail) {
        errno = EIO;
        return -1;
    }
    if (length > sizeof(random_log) - random_used)
        bail("too many random bytes requested");
    for (i = 0; i < length; i++) {
        p[i] = (unsigned char) ((random_counter * 167U + 13U) & 0xff);
        random_counter++;
        random_log[random_used++] = p[i];
    }
    return 0;
}

static int
fake_close(int fd)
{
    if (fd < socket_base || fd >= socket_base + nsockets)
        bail("unexpected close of %d", fd);
    if (!socket_open[fd - socket_base])
        bail("socket %d closed twice", fd);
    socket_open[fd - socket_base] = false;
    socket_closes++;
    return 0;
}


/*
**  Helpers of the tests.
*/

/* Record when the last warning was issued relative to the requests. */
static void t_warn(size_t, const char *, va_list, int)
    __attribute__((__format__(printf, 2, 0)));

static void
t_warn(size_t len UNUSED, const char *format, va_list args, int err UNUSED)
{
    warn_count++;
    sends_at_warning = nsent;
    vsnprintf(last_warn, sizeof(last_warn), format, args);
}

static void
reset(void)
{
    memset(sent, 0, sizeof(sent));
    memset(script, 0, sizeof(script));
    memset(queue, 0, sizeof(queue));
    nsent = nqueued = nreceived = 0;
    lookups = sends_at_lookup = 0;
    interrupt_select = false;
    recv_error = 0;
    random_calls = random_fail = socket_closes = 0;
    memset(random_log, 0, sizeof(random_log));
    random_used = 0;
    flood_kind = R_NONE;
    flood_count = 0;
    memset(t_bound, 0, sizeof(t_bound));
    socket_base = 7;
    nsockets = 0;
    memset(nonblocking, 0, sizeof(nonblocking));
    nonblocking_fail = bind_fail = interrupt_send = false;
    failed_port = 0;
    tick = (struct timeval) {10, 500000};
    wall = (struct timeval) {1000, 500000};
    last_timeout = (struct timeval) {-1, 0};
    first_timed_out = false;
    warn_count = sends_at_warning = 0;
    last_warn[0] = '\0';
}

static void
setup(rad_config_t *config)
{
    initialize_radconf(config);
    config->radhost = t_host;
    config->lochost = t_host;
    config->secret = t_secret;
    config->radport = 1812;
}

/* Use a different secret on the backup, longer than both the HMAC block
   and the maximum User-Password length. */
static void
setup_servers(rad_config_t *primary, rad_config_t *backup)
{
    setup(primary);
    setup(backup);
    primary->next = backup;
    backup->radport = 1813;
    memset(t_backup_secret, 's', sizeof(t_backup_secret) - 1);
    backup->secret = t_backup_secret;
}

/* Calls rad_auth with copies of the strings, which it takes as char *. */
static int
auth(rad_config_t *config, const char *user, const char *password)
{
    char u[512], p[512];
    int i, result;

    if (strlen(user) >= sizeof(u) || strlen(password) >= sizeof(p))
        bail("test string too long");
    strlcpy(u, user, sizeof(u));
    strlcpy(p, password, sizeof(p));
    result = rad_auth(config, u, p);
    for (i = 0; i < nsockets; i++)
        if (socket_open[i])
            bail("socket %d left open", socket_base + i);
    return result;
}

/* Whether the attributes of a packet are well-formed. */
static bool
attrs_ok(const unsigned char *p, size_t len)
{
    size_t off = T_HEADER_LEN;

    if (len < T_HEADER_LEN)
        return false;
    while (off < len) {
        if (len - off < 2 || p[off + 1] < 2 || p[off + 1] > len - off)
            return false;
        off += p[off + 1];
    }
    return true;
}

/* Returns the offset of the value of the first attribute of that type in a
   well-formed packet, or 0, and its length in vlen. */
static size_t
find_attr(const unsigned char *p, size_t len, unsigned char type, size_t *vlen)
{
    size_t off = T_HEADER_LEN;

    *vlen = 0;
    if (!attrs_ok(p, len))
        return 0;
    while (off < len) {
        if (p[off] == type) {
            *vlen = (size_t) p[off + 1] - 2;
            return off + 2;
        }
        off += p[off + 1];
    }
    return 0;
}

/* Whether the Message-Authenticator of a request is right. */
static bool
request_ma_ok(const unsigned char *p, size_t len, const char *secret)
{
    unsigned char copy[T_PACKET], digest[MD5_DIGESTSIZE];
    size_t off, vlen;

    off = find_attr(p, len, T_MA, &vlen);
    if (off == 0 || vlen != MD5_DIGESTSIZE)
        return false;
    memcpy(copy, p, len);
    memset(copy + off, 0, MD5_DIGESTSIZE);
    t_hmac_md5(secret, copy, len, digest);
    return memcmp(digest, p + off, MD5_DIGESTSIZE) == 0;
}

/* Whether the User-Password of a request has the given length on the wire
   and hides the password, padded with nul octets (RFC 2865, section 5.2). */
static bool
password_ok(const unsigned char *p, size_t len, const char *password,
            size_t wirelen, const char *secret)
{
    unsigned char clear[256], digest[MD5_DIGESTSIZE];
    const unsigned char *prev = p + 4;
    size_t off, vlen, i, j, plen = strlen(password);

    off = find_attr(p, len, T_PASSWORD, &vlen);
    if (off == 0 || vlen != wirelen || vlen % 16 != 0 || plen > vlen)
        return false;
    for (i = 0; i < vlen; i += 16) {
        t_md5_two(secret, strlen(secret), prev, 16, digest);
        for (j = 0; j < 16; j++)
            clear[i + j] = p[off + i + j] ^ digest[j];
        prev = p + off + i;
    }
    if (memcmp(clear, password, plen) != 0)
        return false;
    for (i = plen; i < vlen; i++)
        if (clear[i] != 0)
            return false;
    return true;
}


/*
**  The tests.
*/
static void
test_helpers(void)
{
    unsigned char digest[MD5_DIGESTSIZE];
    static const unsigned char case1[] = {0x92, 0x94, 0x72, 0x7a, 0x36, 0x38,
                                          0xbb, 0x1c, 0x13, 0xf4, 0x8e, 0xf8,
                                          0x15, 0x8b, 0xfc, 0x9d};
    static const unsigned char case2[] = {0x75, 0x0c, 0x78, 0x3e, 0x6a, 0xb0,
                                          0xb5, 0x03, 0xea, 0xa8, 0x6e, 0x31,
                                          0x0a, 0x5d, 0xb7, 0x38};
    static const unsigned char case6[] = {0x6b, 0x1a, 0xb7, 0xfe, 0x4b, 0xd7,
                                          0xbf, 0x8f, 0x0b, 0x62, 0xe6, 0xce,
                                          0x61, 0xb9, 0xd0, 0xcd};
    char key[81];
    const char *data = "what do ya want for nothing?";

    /* RFC 2202 test cases 1, 2 and 6, for the HMAC-MD5 of the fake server. */
    memset(key, 0x0b, 16);
    key[16] = '\0';
    t_hmac_md5(key, (const unsigned char *) "Hi There", 8, digest);
    is_blob(case1, digest, sizeof(case1), "test HMAC-MD5: RFC 2202 case 1");
    t_hmac_md5("Jefe", (const unsigned char *) data, strlen(data), digest);
    is_blob(case2, digest, sizeof(case2), "test HMAC-MD5: RFC 2202 case 2");
    memset(key, 0xaa, 80);
    key[80] = '\0';
    data = "Test Using Larger Than Block-Size Key - Hash Key First";
    t_hmac_md5(key, (const unsigned char *) data, strlen(data), digest);
    is_blob(case6, digest, sizeof(case6), "test HMAC-MD5: RFC 2202 case 6");
}

/* Check both sides of the select limit without calling FD_SET. */
static void
test_socket_limit(void)
{
    sending_t request = {0};

    reset();
    request.sock = -1;
    socket_base = FD_SETSIZE - 1;
    is_int(FD_SETSIZE - 1, reply_socket(&request, &request),
           "last descriptor that fits in fd_set is usable");
    fake_close(request.sock);

    reset();
    request.sock = -1;
    socket_base = FD_SETSIZE;
    is_int(-1, reply_socket(&request, &request),
           "descriptor at FD_SETSIZE is rejected");
    is_string("RADIUS socket descriptor too large for select", last_warn,
              "reported the descriptor limit");
    is_int(1, socket_closes, "closed the unusable socket");
}

static void
test_request(void)
{
    rad_config_t config;
    char prefix[] = "news-", suffix[] = "@example.com";
    const char expected[] = "news-alice@example.org";
    size_t off, vlen;
    int result;

    reset();
    setup(&config);
    script[0][0] = R_ACCEPT_MA;
    result = auth(&config, "user", "password");
    is_int(0, result, "accept with a valid Message-Authenticator is accepted");
    is_int(1, nsent, "one request sent");
    is_int(1, socket_closes, "socket closed");
    is_int((long) sent[0].length, (sent[0].packet[2] << 8) | sent[0].packet[3],
           "request Length matches the octets sent");
    ok(attrs_ok(sent[0].packet, sent[0].length),
       "request attributes are well-formed");
    is_int(17, (long) random_used,
           "one identifier and 16 authenticator octets read");
    is_int(1, random_calls, "one getentropy call per request");
    is_int(random_log[0], sent[0].packet[1],
           "request identifier comes from getentropy()");
    is_blob(random_log + 1, sent[0].packet + 4, 16,
            "Request Authenticator comes from getentropy()");
    ok(sent[0].length > 21 && sent[0].packet[20] == T_MA
           && sent[0].packet[21] == 18,
       "Message-Authenticator is the first attribute");
    ok(request_ma_ok(sent[0].packet, sent[0].length, t_secret),
       "Message-Authenticator of the request is right");
    off = find_attr(sent[0].packet, sent[0].length, T_USER_NAME, &vlen);
    ok(off != 0 && vlen == 4 && memcmp(sent[0].packet + off, "user", 4) == 0,
       "User-Name sent");
    ok(password_ok(sent[0].packet, sent[0].length, "password", 16, t_secret),
       "User-Password hidden with the Request Authenticator");

    /* A client-supplied realm takes precedence over the suffix. */
    reset();
    setup(&config);
    config.prefix = prefix;
    config.suffix = suffix;
    script[0][0] = R_ACCEPT_MA;
    is_int(0, auth(&config, "alice@example.org", "password"),
           "username with a realm accepted");
    off = find_attr(sent[0].packet, sent[0].length, T_USER_NAME, &vlen);
    ok(off != 0 && vlen == sizeof(expected) - 1
           && memcmp(sent[0].packet + off, expected, vlen) == 0,
       "prefix applied and client-supplied realm preserved");

    /* No request without random identifier and authenticator. */
    reset();
    setup(&config);
    random_fail = 1;
    script[0][0] = R_ACCEPT_MA;
    result = auth(&config, "user", "password");
    is_int(-2, result, "getentropy failure reported");
    is_int(0, nsent, "nothing sent after getentropy failure");
}

static void
test_lengths(void)
{
    rad_config_t config;
    char user[300], password[200], expected[600];
    char prefix[] = "pre-", suffix[] = "@suf";
    size_t off, vlen;
    int result;

    /* 4 + 245 + 4 = 253 octets, the maximum, with prefix and suffix. */
    reset();
    setup(&config);
    config.prefix = prefix;
    config.suffix = suffix;
    memset(user, 'a', 245);
    user[245] = '\0';
    snprintf(expected, sizeof(expected), "%s%s%s", prefix, user, suffix);
    script[0][0] = R_REJECT_MA;
    result = auth(&config, user, "password");
    is_int(-1, result, "253-octet User-Name: reject received");
    is_int(1, nsent, "253-octet User-Name: sent");
    off = find_attr(sent[0].packet, sent[0].length, T_USER_NAME, &vlen);
    is_int(253, (long) vlen, "253-octet User-Name: attribute length");
    ok(off != 0 && memcmp(sent[0].packet + off, expected, 253) == 0,
       "253-octet User-Name: prefix, name and suffix");

    reset();
    setup(&config);
    config.prefix = prefix;
    config.suffix = suffix;
    memset(user, 'a', 246);
    user[246] = '\0';
    script[0][0] = R_ACCEPT_MA;
    result = auth(&config, user, "password");
    is_int(-2, result, "254-octet User-Name: refused");
    is_int(0, nsent, "254-octet User-Name: nothing sent");

    /* User-Password: at most 128 octets, at least 16 on the wire. */
    reset();
    setup(&config);
    memset(password, 'p', 128);
    password[128] = '\0';
    script[0][0] = R_REJECT_MA;
    result = auth(&config, "user", password);
    is_int(-1, result, "128-octet password: reject received");
    is_int(1, nsent, "128-octet password: sent");
    ok(password_ok(sent[0].packet, sent[0].length, password, 128, t_secret),
       "128-octet password: 128-octet User-Password");

    reset();
    setup(&config);
    memset(password, 'p', 129);
    password[129] = '\0';
    script[0][0] = R_ACCEPT_MA;
    result = auth(&config, "user", password);
    is_int(-2, result, "129-octet password: refused");
    is_int(0, nsent, "129-octet password: nothing sent");

    reset();
    setup(&config);
    script[0][0] = R_REJECT_MA;
    result = auth(&config, "user", "");
    is_int(-1, result, "empty password: reject received");
    ok(attrs_ok(sent[0].packet, sent[0].length),
       "empty password: request attributes are well-formed");
    ok(password_ok(sent[0].packet, sent[0].length, "", 16, t_secret),
       "empty password: 16-octet User-Password");
}

/* select reports readiness a second before a reply is available. */
static void
test_spurious_readiness(int error, const char *name)
{
    rad_config_t config;

    reset();
    setup(&config);
    recv_error = error;
    script[0][0] = R_ACCEPT_MA;
    is_int(0, auth(&config, "user", "password"),
           "%s: accept a reply after spurious readiness", name);
    ok(nonblocking[0], "%s: reply socket is nonblocking", name);
    ok(last_timeout.tv_sec == 3 && last_timeout.tv_usec == 0,
       "%s: three seconds left on the original deadline", name);
    is_int(1, nsent, "%s: no retransmission", name);
    is_int(0, warn_count, "%s: no warning for spurious readiness", name);
}

static void
test_replies(void)
{
    static const struct {
        enum t_reply kind;
        const char *name;
    } bad[] = {
        {R_WRONG_ID,      "accept with another identifier"              },
        {R_WRONG_AUTH,    "accept with a wrong Response Authenticator"  },
        {R_BAD_MA,        "accept with a wrong Message-Authenticator"   },
        {R_TWO_MA,        "two Message-Authenticators, first valid"     },
        {R_TWO_MA_LAST,   "two Message-Authenticators, last valid"      },
        {R_SHORT_MA,      "accept with a 17-octet Message-Authenticator"},
        {R_ATTR_ZERO,     "accept with an attribute of length 0"        },
        {R_ATTR_OVERRUN,  "accept with an attribute beyond the packet"  },
        {R_ATTR_TRAILING, "accept with a lone octet after attributes"   },
        {R_LENGTH_LONG,   "Length beyond the octets read"               },
        {R_LENGTH_MAX,    "Length of 65535"                             },
        {R_LENGTH_SHORT,  "Length shorter than the header"              },
        {R_TRUNCATED,     "three-octet datagram"                        },
        {R_OTHER_CODE,    "unexpected reply code"                       },
        {R_OTHER_HOST,    "accept from another address"                 },
        {R_OTHER_PORT,    "accept from another port"                    },
    };
    rad_config_t config;
    size_t i;
    int result;

    for (i = 0; i < ARRAY_SIZE(bad); i++) {
        reset();
        setup(&config);
        script[0][0] = bad[i].kind;
        result = auth(&config, "user", "wrong-password");
        is_int(-2, result, "%s: not accepted", bad[i].name);

        reset();
        setup(&config);
        script[0][0] = bad[i].kind;
        script[0][1] = R_REJECT_MA;
        result = auth(&config, "user", "wrong-password");
        is_int(-1, result, "%s: discarded, the real reject is used",
               bad[i].name);
        is_int(1, nsent, "%s: discarded within the same wait", bad[i].name);
        /* Check that framing failed before checking the authenticator. */
        if (bad[i].kind == R_LENGTH_LONG || bad[i].kind == R_LENGTH_MAX
            || bad[i].kind == R_LENGTH_SHORT)
            is_string("received badly-sized packet", last_warn,
                      "%s: bad Length", bad[i].name);
        if (bad[i].kind == R_TRUNCATED)
            is_string("received short RADIUS header", last_warn,
                      "%s: short header", bad[i].name);
        if (bad[i].kind == R_TWO_MA || bad[i].kind == R_TWO_MA_LAST
            || bad[i].kind == R_SHORT_MA || bad[i].kind == R_ATTR_ZERO
            || bad[i].kind == R_ATTR_OVERRUN || bad[i].kind == R_ATTR_TRAILING)
            is_string("received packet with malformed attributes", last_warn,
                      "%s: malformed attributes", bad[i].name);
    }

    /* Replies that are fine, and the secure default. */
    reset();
    setup(&config);
    script[0][0] = R_ACCEPT;
    is_int(-2, auth(&config, "user", "password"),
           "accept without Message-Authenticator is discarded by default");
    reset();
    setup(&config);
    script[0][0] = R_PADDED;
    is_int(0, auth(&config, "user", "password"),
           "octets after the Length of a reply are padding");

    reset();
    setup(&config);
    script[0][0] = R_CHALLENGE;
    is_int(-1, auth(&config, "user", "password"),
           "Access-Challenge ends authentication without accepting");
    is_int(1, nsent, "no retry after Access-Challenge");

    reset();
    setup(&config);
    interrupt_select = true;
    recv_error = EINTR;
    script[0][0] = R_ACCEPT_MA;
    is_int(0, auth(&config, "user", "password"),
           "resume the wait after EINTR from select and recvfrom");
    is_int(1, nsent, "no retransmission after EINTR");
    is_int(0, warn_count, "no warning for interrupted calls");

    test_spurious_readiness(EAGAIN, "EAGAIN");
    test_spurious_readiness(EWOULDBLOCK, "EWOULDBLOCK");

    /* A clock change during an interrupted wait must not delay a retry. */
    reset();
    setup(&config);
    interrupt_select = true;
    script[1][0] = R_ACCEPT_MA;
    is_int(0, auth(&config, "user", "password"), "retry after a clock step");
    is_int(3, (long) last_timeout.tv_sec, "remaining seconds after EINTR");
    is_int(250000, (long) last_timeout.tv_usec, "remaining microseconds");

    /* A discarded reply does not change the request sent again. */
    reset();
    setup(&config);
    script[0][0] = R_LENGTH_LONG;
    script[1][0] = R_ACCEPT_MA;
    result = auth(&config, "user", "password");
    is_int(0, result, "retry after a discarded reply: accepted");
    is_int(2, nsent, "retry after a discarded reply: sent twice");
    ok(first_timed_out, "discarded reply: wait for timeout before retrying");
    ok(last_timeout.tv_sec == 4 && last_timeout.tv_usec == 0,
       "discarded reply: four-second wait before retry");
    ok(sent[0].length == sent[1].length
           && memcmp(sent[0].packet, sent[1].packet, sent[0].length) == 0,
       "retry after a discarded reply: same request");
}

/* A flood of discarded packets gives a bounded number of warnings. */
static void
test_flood(void)
{
    rad_config_t config;
    int result;

    reset();
    setup(&config);
    flood_kind = R_WRONG_AUTH;
    flood_count = 20;
    script[0][0] = R_REJECT_MA;
    result = auth(&config, "user", "wrong-password");
    is_int(-1, result, "20 forged replies: the real reject is used");
    is_int(1, nsent, "20 forged replies: within the same wait");
    is_int(4, warn_count, "20 forged replies: 3 warnings and a summary");
    is_string("17 more packets discarded", last_warn,
              "20 forged replies: summary of the others");

    reset();
    setup(&config);
    flood_kind = R_WRONG_AUTH;
    flood_count = 4;
    script[0][0] = R_REJECT_MA;
    result = auth(&config, "user", "wrong-password");
    is_int(-1, result, "4 discarded replies: the real reject is used");
    is_string("1 more packet discarded", last_warn, "singular summary");

    reset();
    setup(&config);
    flood_kind = R_WRONG_AUTH;
    flood_count = 3;
    script[0][0] = R_REJECT_MA;
    result = auth(&config, "user", "wrong-password");
    is_int(-1, result, "3 forged replies: the real reject is used");
    is_int(3, warn_count, "3 forged replies: 3 warnings, no summary");
}

/* Check both the source address and the NAS-IP-Address on failover. */
static void
check_local(unsigned int i, const char *host)
{
    struct in_addr local;
    size_t off, len;

    if (inet_aton(host, &local) == 0)
        bail("bad address in test");
    is_blob(&local, &sent[i].local, sizeof(local), "request %u sent from %s",
            i + 1, host);
    off = find_attr(sent[i].packet, sent[i].length, T_NAS_IP, &len);
    ok(off != 0 && len == sizeof(local)
           && memcmp(&local, sent[i].packet + off, len) == 0,
       "request %u has NAS-IP-Address %s", i + 1, host);
}

/* Server-specific failures must not prevent use of another server. */
static void
test_failover(void)
{
    rad_config_t primary, backup;
    char missing[] = "missing.invalid";

    setup_servers(&primary, &backup);

    reset();
    backup.radhost = missing;
    script[0][0] = R_ACCEPT_MA;
    is_int(0, auth(&primary, "user", "password"),
           "unresolvable backup: primary still usable");
    is_int(1812, sent[0].port, "contacted the primary");
    is_int(0, lookups, "primary accepted without looking up the backup");

    reset();
    script[1][0] = R_ACCEPT_MA;
    is_int(0, auth(&primary, "user", "password"),
           "primary answers on retry after backup lookup fails");
    is_int(1, lookups, "failed backup lookup is not repeated");
    is_int(1, sends_at_lookup, "backup lookup follows the first request");
    is_int(1812, sent[1].port, "retried the primary");
    backup.radhost = t_host;

    reset();
    primary.radhost = missing;
    script[0][0] = R_ACCEPT_MA;
    is_int(0, auth(&primary, "user", "password"),
           "unresolvable primary: backup still usable");
    is_int(1813, sent[0].port, "contacted the backup");
    primary.radhost = t_host;

    reset();
    primary.lochost = missing;
    script[0][0] = R_ACCEPT_MA;
    is_int(0, auth(&primary, "user", "password"),
           "unresolvable local address: backup still usable");
    is_int(1813, sent[0].port, "skipped the primary");
    primary.lochost = t_host;

    reset();
    interrupt_send = true;
    script[0][0] = R_ACCEPT_MA;
    is_int(0, auth(&primary, "user", "password"), "retry interrupted send");
    is_int(1812, sent[0].port, "retried on the same server");
    is_int(0, warn_count, "no warning for interrupted send");

    reset();
    failed_port = 1812;
    script[0][0] = R_ACCEPT_MA;
    is_int(0, auth(&primary, "user", "password"),
           "backup answers after send failure");
    is_int(1813, sent[0].port, "sent to the backup");
    is_int(1, warn_count, "reported send failure");

    reset();
    backup.lochost = missing;
    script[0][0] = R_REJECT_MA;
    script[1][0] = R_ACCEPT_MA;
    is_int(-1, auth(&primary, "user", "password"), "primary rejects");
    is_int(1, nsent, "no failover after a rejection");
    is_int(0, lookups, "no backup lochost lookup after a rejection");

    reset();
    primary.next = NULL;
    failed_port = 1812;
    is_int(-2, auth(&primary, "user", "password"),
           "send failure reported as a communication error");
    is_int(1, socket_closes, "socket closed after send failures");
}

/* Skip only servers whose requests cannot be built. */
static void
test_servers(void)
{
    rad_config_t primary, backup;
    char user[300], suffix[] = "@backup.example.net";
    int result;
    unsigned int i;

    /* Two servers with different local addresses, both usable. */
    reset();
    setup_servers(&primary, &backup);
    backup.lochost = t_host2;
    script[0][0] = R_ACCEPT_MA;
    result = auth(&primary, "user", "password");
    is_int(0, result, "two servers: primary accepts");
    is_int(0x7f000001L, (long) ntohl(sent[0].local.s_addr),
           "two servers: bound to the primary's lochost");

    reset();
    script[2][0] = R_ACCEPT_MA;
    result = auth(&primary, "user", "password");
    is_int(0, result, "two servers: primary answers on retry");
    is_int(3, nsent, "two servers: tried both before retrying");
    is_int(1813, sent[1].port, "second request went to the backup");
    check_local(0, t_host);
    check_local(1, t_host2);
    check_local(2, t_host);
    is_int(sent[0].socket, sent[2].socket, "retry uses the original socket");
    is_int(2, socket_closes, "both local sockets closed");

    reset();
    nonblocking_fail = true;
    script[0][0] = R_ACCEPT_MA;
    is_int(0, auth(&primary, "user", "password"),
           "backup answers if the primary socket cannot be made nonblocking");
    is_int(1813, sent[0].port, "skipped the blocking socket");
    ok(nonblocking[1], "backup socket is nonblocking");
    is_int(1, warn_count, "reported failure to set nonblocking mode");
    is_int(2, socket_closes, "failed and backup sockets closed");

    reset();
    bind_fail = true;
    script[0][0] = R_ACCEPT_MA;
    result = auth(&primary, "user", "password");
    is_int(0, result, "cannot bind primary address: backup answers");
    is_int(1813, sent[0].port, "failed bind: contacted the backup");
    check_local(0, t_host2);
    is_int(2, socket_closes, "failed bind and backup sockets closed");

    reset();
    backup.lochost = t_host;
    script[1][0] = R_ACCEPT_MA;
    result = auth(&primary, "user", "two password blocks");
    is_int(0, result, "two servers: backup answers after primary timeout");
    is_int(2, nsent, "two servers: tried the backup");
    ok(request_ma_ok(sent[0].packet, sent[0].length, t_secret),
       "primary Message-Authenticator uses its own secret");
    ok(request_ma_ok(sent[1].packet, sent[1].length, t_backup_secret),
       "backup Message-Authenticator uses its 129-octet secret");
    ok(password_ok(sent[1].packet, sent[1].length, "two password blocks", 32,
                   t_backup_secret),
       "backup User-Password uses its full secret for both blocks");
    ok(first_timed_out, "silent primary: wait for timeout before failover");
    ok(last_timeout.tv_sec == 4 && last_timeout.tv_usec == 0,
       "silent primary: four-second wait before failover");
    is_int(1, warn_count, "silent primary: one warning");
    is_int(1, sends_at_warning,
           "report the timeout before sending to the backup");
    is_int(1, nsockets, "same local address uses one socket");
    is_int(1, socket_closes, "shared socket closed once");

    reset();
    backup.lochost = t_host2;
    result = auth(&primary, "user", "password");
    is_int(-2, result, "neither server answers");
    is_int(6, nsent, "neither server answers: six requests sent");
    for (i = 0; i < 6; i++)
        is_int(i % 2 == 0 ? 1812 : 1813, sent[i].port,
               "neither server answers: request %u to the %s", i + 1,
               i % 2 == 0 ? "primary" : "backup");
    is_int(2, socket_closes, "both sockets closed after final timeout");

    reset();
    random_fail = 2;
    result = auth(&primary, "user", "password");
    is_int(-2, result, "getentropy failure for backup reported");
    is_int(0, nsent, "nothing sent after backup getentropy failure");

    /* 235 + 19 = 254 octets with the suffix: too long for that server. */
    memset(user, 'a', 235);
    user[235] = '\0';

    reset();
    setup_servers(&primary, &backup);
    backup.lochost = t_host2;
    backup.suffix = suffix;
    script[0][0] = R_ACCEPT_MA;
    result = auth(&primary, user, "password");
    is_int(0, result, "backup User-Name too long: primary accepts");
    is_int(1, nsent, "backup User-Name too long: one request");
    is_int(1812, sent[0].port, "backup User-Name too long: sent to primary");
    is_int(0x7f000001L, (long) ntohl(sent[0].local.s_addr),
           "backup User-Name too long: bound to the primary's lochost");

    reset();
    setup_servers(&primary, &backup);
    backup.lochost = t_host2;
    primary.suffix = suffix;
    script[0][0] = R_ACCEPT_MA;
    result = auth(&primary, user, "password");
    is_int(0, result, "primary User-Name too long: backup accepts");
    is_int(1, nsent, "primary User-Name too long: one request");
    is_int(1813, sent[0].port, "primary User-Name too long: sent to backup");
    is_int(0x7f000002L, (long) ntohl(sent[0].local.s_addr),
           "primary User-Name too long: bound to the backup's lochost");

    reset();
    setup_servers(&primary, &backup);
    primary.suffix = suffix;
    backup.suffix = suffix;
    script[0][0] = R_ACCEPT_MA;
    result = auth(&primary, user, "password");
    is_int(-2, result, "User-Name too long for every server: refused");
    is_int(0, nsent, "User-Name too long for every server: nothing sent");
}

static void
write_config(char *path, const char *text)
{
    int fd;
    FILE *f;

    fd = mkstemp(path);
    if (fd < 0)
        sysbail("cannot create temporary file");
    f = fdopen(fd, "w");
    if (f == NULL || fputs(text, f) == EOF || fclose(f) == EOF)
        sysbail("cannot write %s", path);
}

/* Invalid configurations cause read_config to exit. */
static void
read_bad_config(void *path)
{
    rad_config_t config;

    alarm(10);
    initialize_radconf(&config);
    read_config(path, &config);
}

static void
check_bad_config(const char *text, const char *error, const char *name)
{
    char path[] = "radius-t.XXXXXX";

    write_config(path, text);
    is_function_output(read_bad_config, path, 1, error, "%s", name);
    unlink(path);
}

/* Read a configuration with one or two servers.  Only the last replies. */
static int
auth_config(const char *text, enum t_reply kind)
{
    char path[] = "radius-t.XXXXXX";
    rad_config_t *config, *next;
    int result;

    write_config(path, text);
    reset();
    config = get_radconf();
    read_config(path, config);
    unlink(path);
    script[config->next == NULL ? 0 : 1][0] = kind;
    result = auth(config, "user", "password");
    for (; config != NULL; config = next) {
        next = config->next;
        free(config->radhost);
        free(config->lochost);
        free(config->secret);
        free(config);
    }
    return result;
}

static void
test_config(void)
{
    static const char base[] = "server test {\n"
                               "    radhost: 127.0.0.1\n"
                               "    radport: 1812\n"
                               "    lochost: 127.0.0.1\n"
                               "    secret: test-secret\n";
    char text[512];

    snprintf(text, sizeof(text),
             "%s}\nserver backup {\n"
             "    radhost: 127.0.0.2\n}\n",
             base);
    check_bad_config(text, "missing secret in RADIUS server block 2\n",
                     "backup without secret");
    snprintf(text, sizeof(text),
             "%s}\nserver backup {\n"
             "    secret: test-secret\n}\n",
             base);
    check_bad_config(text, "missing radhost in RADIUS server block 2\n",
                     "backup without radhost");

    snprintf(text, sizeof(text), "%s%s", base, "    ignore-source: true\n}\n");
    is_int(0, auth_config(text, R_OTHER_HOST),
           "ignore-source permits a reply from another address");
    snprintf(text, sizeof(text), "%s%s", base, "}\n");
    is_int(-2, auth_config(text, R_ACCEPT),
           "default: accept without Message-Authenticator discarded");
    is_int(0, auth_config(text, R_ACCEPT_MA),
           "default: accept with Message-Authenticator accepted");
    snprintf(text, sizeof(text), "%s%s", base,
             "    require-message-authenticator: true\n}\n");
    is_int(-2, auth_config(text, R_ACCEPT),
           "require-message-authenticator: accept without it discarded");
    is_int(0, auth_config(text, R_ACCEPT_MA),
           "require-message-authenticator: accept with it accepted");
    snprintf(text, sizeof(text), "%s%s", base,
             "    require-message-authenticator: false\n}\n");
    is_int(0, auth_config(text, R_ACCEPT),
           "require-message-authenticator false: accept without it accepted");
    is_int(-2, auth_config(text, R_BAD_MA),
           "require-message-authenticator false: invalid attribute discarded");

    snprintf(text, sizeof(text),
             "%s    require-message-authenticator: false\n}\n"
             "server backup {\n"
             "    radhost: 127.0.0.2\n"
             "    radport: 1812\n"
             "    lochost: 127.0.0.1\n"
             "    secret: test-secret\n}\n",
             base);
    is_int(-2, auth_config(text, R_ACCEPT),
           "primary's opt-out does not apply to the backup");
    is_int(0, auth_config(text, R_ACCEPT_MA),
           "backup accepts a valid Message-Authenticator");
    is_int(2, nsent, "backup answered after the primary timed out");
}

int
main(void)
{
    plan_lazy();
    alarm(60);

    /* Count the warnings of rad_auth instead of printing them. */
    message_handlers_warn(1, t_warn);

    test_helpers();
    test_socket_limit();
    test_request();
    test_lengths();
    test_replies();
    test_flood();
    test_servers();
    test_failover();
    test_config();
    alarm(0);
    return 0;
}
