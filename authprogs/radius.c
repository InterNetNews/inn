/*
**  Authenticate a user against a remote radius server.
*/

#include "portable/system.h"

#include <ctype.h>
#include <errno.h>
#include <netdb.h>
#include <signal.h>

#ifdef HAVE_SYS_TIME_H
#    include <sys/time.h>
#endif
#include <time.h>

/* Needed on AIX 4.1 to get fd_set and friends. */
#if HAVE_SYS_SELECT_H
#    include <sys/select.h>
#endif

#include "conffile.h"
#include "inn/innconf.h"
#include "inn/libinn.h"
#include "inn/md5.h"
#include "inn/messages.h"
#include "inn/nntp.h"
#include "inn/paths.h"

#include "libinnauth.h"

#define RADIUS_LOCAL_PORT   NNTP_PORT

#define AUTH_VECTOR_LEN     16

/* Limits on the size of a RADIUS packet (RFC 2865, section 3), of an
   attribute (section 5) and of a password (section 5.2). */
#define RADIUS_HEADER_LEN   (4 + AUTH_VECTOR_LEN)
#define RADIUS_MAX_PACKET   4096
#define RADIUS_MAX_ATTR     255
#define RADIUS_MAX_PASSWORD 128

/* nnrpd stops a helper after five seconds without output.  Report each
   timeout before then so that retries and failover can proceed. */
#define RADIUS_TIMEOUT      4

/* Number of packets discarded during a wait that are reported one by one. */
#define RADIUS_DISCARD_WARN 3U

typedef struct _rad_config_t {
    char *secret; /* pseudo encryption thingy secret that radius uses */

    char *radhost; /* parameters for talking to the remote radius server */
    int radport;
    char *lochost;
    int locport;

    char *prefix, *suffix; /* futz with the username, if necessary */
    int ignore_source;
    int require_ma; /* require a Message-Authenticator in replies */

    struct _rad_config_t *next; /* point to any additional servers */
} rad_config_t;

/* A request, with its Request Authenticator at offset 4 of the packet. */
typedef struct _sending_t {
    unsigned char packet[RADIUS_MAX_PACKET];
    size_t length;
    struct sockaddr_in sinl, sinr;
    int sock; /* owned by the first request using this local address */
    struct _sending_t *next;
} sending_t;

static void
free_requests(sending_t *request)
{
    sending_t *next;

    while (request != NULL) {
        next = request->next;
        if (request->sock >= 0)
            close(request->sock);
        free(request);
        request = next;
    }
}

#define RADlbrace  1
#define RADrbrace  2
#define RADserver  10
#define RADhost    11
#define RADsecret  12
#define RADport    13
#define RADlochost 14
#define RADlocport 15
#define RADprefix  16
#define RADsuffix  17
#define RADsource  18
#define RADreqma   19

static CONFTOKEN radtoks[] = {
    {RADlbrace,  (char *) "{"                             },
    {RADrbrace,  (char *) "}"                             },
    {RADserver,  (char *) "server"                        },
    {RADhost,    (char *) "radhost:"                      },
    {RADsecret,  (char *) "secret:"                       },
    {RADport,    (char *) "radport:"                      },
    {RADlochost, (char *) "lochost:"                      },
    {RADlocport, (char *) "locport:"                      },
    {RADprefix,  (char *) "prefix:"                       },
    {RADsuffix,  (char *) "suffix:"                       },
    {RADsource,  (char *) "ignore-source:"                },
    {RADreqma,   (char *) "require-message-authenticator:"},
    {0,          NULL                                     }
};

static rad_config_t *
get_radconf(void)
{
    rad_config_t *new;

    new = xcalloc(1, sizeof(rad_config_t));
    new->next = NULL;

    return new;
}

/*
**  Parse the boolean value of a keyword in the configuration file.
*/
static int
parse_boolean(const char *value, const char *keyword, int lineno)
{
    if (strcasecmp(value, "true") == 0 || strcasecmp(value, "yes") == 0
        || strcasecmp(value, "on") == 0)
        return 1;
    else if (strcasecmp(value, "false") == 0 || strcasecmp(value, "no") == 0
             || strcasecmp(value, "off") == 0)
        return 0;
    die("expected true or false after %s on line %d", keyword, lineno);
}

static int
read_config(char *authfile, rad_config_t *radconf)
{
    int inbrace;
    unsigned int server = 0;
    rad_config_t *radconfig = NULL;
    CONFFILE *file;
    CONFTOKEN *token;
    int type;
    char *iter;

    if ((file = CONFfopen(authfile)) == NULL)
        sysdie("cannot open config file %s", authfile);

    inbrace = 0;
    while ((token = CONFgettoken(radtoks, file)) != NULL) {
        if (!inbrace) {
            if (token->type != RADserver)
                die("expected server keyword on line %d", file->lineno);
            if ((token = CONFgettoken(0, file)) == NULL)
                die("expected server name on line %d", file->lineno);
            if ((token = CONFgettoken(radtoks, file)) == NULL
                || token->type != RADlbrace)
                die("expected { on line %d", file->lineno);
            inbrace = 1;

            if (radconfig == NULL)
                radconfig = radconf;
            else {
                radconfig->next = get_radconf();
                radconfig = radconfig->next;
            }
        } else {
            type = token->type;
            if (type == RADrbrace)
                inbrace = 0;
            else {
                if ((token = CONFgettoken(0, file)) == NULL)
                    die("keyword with no value on line %d", file->lineno);
                iter = token->name;

                /* what are we setting? */
                switch (type) {
                case RADsecret:
                    if (radconfig->secret)
                        continue;
                    radconfig->secret = xstrdup(iter);
                    break;
                case RADhost:
                    if (radconfig->radhost)
                        continue;
                    radconfig->radhost = xstrdup(iter);
                    break;
                case RADport:
                    if (radconfig->radport)
                        continue;
                    radconfig->radport = atoi(iter);
                    break;
                case RADlochost:
                    if (radconfig->lochost)
                        continue;
                    radconfig->lochost = xstrdup(iter);
                    break;
                case RADlocport:
                    if (radconfig->locport)
                        continue;
                    radconfig->locport = atoi(iter);
                    break;
                case RADprefix:
                    if (radconfig->prefix)
                        continue;
                    radconfig->prefix = xstrdup(iter);
                    break;
                case RADsuffix:
                    if (radconfig->suffix)
                        continue;
                    radconfig->suffix = xstrdup(iter);
                    break;
                case RADsource:
                    radconfig->ignore_source =
                        parse_boolean(iter, "ignore-source", file->lineno);
                    break;
                case RADreqma:
                    radconfig->require_ma = parse_boolean(
                        iter, "require-message-authenticator", file->lineno);
                    break;
                default:
                    die("unknown keyword on line %d", file->lineno);
                }
            }
        }
    }

    CONFfclose(file);

    for (radconfig = radconf; radconfig != NULL; radconfig = radconfig->next) {
        server++;
        if (radconfig->radhost == NULL)
            die("missing radhost in RADIUS server block %u", server);
        if (radconfig->secret == NULL)
            die("missing secret in RADIUS server block %u", server);
    }

    return (0);
}

#define PW_AUTH_UDP_PORT          1645

#define PW_AUTHENTICATION_REQUEST 1
#define PW_AUTHENTICATION_ACK     2
#define PW_AUTHENTICATION_REJECT  3
#define PW_ACCESS_CHALLENGE       11

#define PW_USER_NAME              1
#define PW_PASSWORD               2

#define PW_SERVICE_TYPE           6
#define PW_SERVICE_AUTH_ONLY      8

#define RAD_NAS_IP_ADDRESS        4 /* IP address */
#define RAD_NAS_PORT              5 /* Integer */

#define PW_MESSAGE_AUTHENTICATOR  80 /* RFC 3579, section 3.2 */

/* Hash a password block with the shared secret as a prefix. */
static void
hash_with_secret(const char *secret, const void *data, size_t length,
                 unsigned char *digest)
{
    struct md5_context context;

    md5_init(&context);
    md5_update(&context, (const unsigned char *) secret, strlen(secret));
    md5_update(&context, data, length);
    md5_final(&context);
    memcpy(digest, context.digest, MD5_DIGESTSIZE);
}

/*
**  Compute HMAC-MD5 (RFC 2104) of data with the shared secret as the key, as
**  used for the Message-Authenticator attribute.
*/
static void
hmac_md5(const char *secret, const unsigned char *data, size_t len,
         unsigned char *digest)
{
    struct md5_context context;
    unsigned char key[MD5_CHUNKSIZE];
    unsigned char pad[MD5_CHUNKSIZE];
    size_t keylen, i;

    memset(key, '\0', sizeof(key));
    keylen = strlen(secret);
    if (keylen > sizeof(key))
        md5_hash((const unsigned char *) secret, keylen, key);
    else
        memcpy(key, secret, keylen);

    for (i = 0; i < sizeof(pad); i++)
        pad[i] = key[i] ^ 0x36;
    md5_init(&context);
    md5_update(&context, pad, sizeof(pad));
    md5_update(&context, data, len);
    md5_final(&context);
    memcpy(digest, context.digest, MD5_DIGESTSIZE);

    for (i = 0; i < sizeof(pad); i++)
        pad[i] = key[i] ^ 0x5c;
    md5_init(&context);
    md5_update(&context, pad, sizeof(pad));
    md5_update(&context, digest, MD5_DIGESTSIZE);
    md5_final(&context);
    memcpy(digest, context.digest, MD5_DIGESTSIZE);

    memset(key, '\0', sizeof(key));
    memset(pad, '\0', sizeof(pad));
}

/*
**  Hide the value of the User-Password attribute, whose length is a multiple
**  of 16 octets, in place (RFC 2865, section 5.2).
*/
static void
hide_password(unsigned char *value, size_t len, const char *secret,
              const unsigned char *vector)
{
    unsigned char digest[MD5_DIGESTSIZE];
    size_t i, j;

    hash_with_secret(secret, vector, AUTH_VECTOR_LEN, digest);
    for (i = 0; i < len; i += MD5_DIGESTSIZE) {
        for (j = 0; j < MD5_DIGESTSIZE; j++)
            value[i + j] ^= digest[j];
        hash_with_secret(secret, value + i, MD5_DIGESTSIZE, digest);
    }
}

/*
**  Append an attribute to a request.  Returns false if the value does not fit
**  in an attribute or in the packet.
*/
static bool
add_attribute(sending_t *sreq, unsigned char type, const void *value,
              size_t len)
{
    if (len > RADIUS_MAX_ATTR - 2
        || len + 2 > sizeof(sreq->packet) - sreq->length)
        return false;
    sreq->packet[sreq->length] = type;
    sreq->packet[sreq->length + 1] = (unsigned char) (len + 2);
    memcpy(sreq->packet + sreq->length + 2, value, len);
    sreq->length += len + 2;
    return true;
}

/*
**  Check the Response Authenticator of a reply (RFC 2865, section 3), which
**  is MD5(Code + Identifier + Length + Request Authenticator + Attributes +
**  secret).  The reply must be at least the size of the header.  Returns true
**  if the reply is authentic.
*/
static bool
reply_authentic(const char *secret, const unsigned char *vector,
                const unsigned char *reply, size_t len)
{
    struct md5_context context;

    md5_init(&context);
    md5_update(&context, reply, 4);
    md5_update(&context, vector, AUTH_VECTOR_LEN);
    md5_update(&context, reply + 4 + AUTH_VECTOR_LEN,
               len - 4 - AUTH_VECTOR_LEN);
    md5_update(&context, (const unsigned char *) secret, strlen(secret));
    md5_final(&context);
    return memcmp(context.digest, reply + 4, AUTH_VECTOR_LEN) == 0;
}

/*
**  Check that the attributes of a reply, which must be at least the size of
**  the header, are well-formed, that is they exactly fill the packet and each
**  of them is at least as long as its type and length octets, and that there
**  is at most one Message-Authenticator attribute, of the right length (RFC
**  3579, section 3.2).  Sets ma to the offset of the value of that attribute,
**  or to 0 if there is none.
*/
static bool
reply_attributes_valid(const unsigned char *reply, size_t len, size_t *ma)
{
    size_t offset = RADIUS_HEADER_LEN;

    *ma = 0;
    while (offset < len) {
        if (len - offset < 2 || reply[offset + 1] < 2
            || reply[offset + 1] > len - offset)
            return false;
        if (reply[offset] == PW_MESSAGE_AUTHENTICATOR) {
            if (*ma != 0 || reply[offset + 1] != 2 + MD5_DIGESTSIZE)
                return false;
            *ma = offset + 2;
        }
        offset += reply[offset + 1];
    }
    return true;
}

/*
**  Check the Message-Authenticator of a reply, whose value is at offset ma.
**  It is HMAC-MD5 of the reply with the Request Authenticator in place of the
**  Response Authenticator, and the value of the Message-Authenticator set to
**  zero (RFC 3579, section 3.2).  The reply is modified in that way, so its
**  Response Authenticator must have been checked before.  Returns true if the
**  value is right.
*/
static bool
reply_ma_valid(const char *secret, const unsigned char *vector,
               unsigned char *reply, size_t len, size_t ma)
{
    unsigned char value[MD5_DIGESTSIZE];
    unsigned char digest[MD5_DIGESTSIZE];

    memcpy(value, reply + ma, MD5_DIGESTSIZE);
    memset(reply + ma, '\0', MD5_DIGESTSIZE);
    memcpy(reply + 4, vector, AUTH_VECTOR_LEN);
    hmac_md5(secret, reply, len, digest);
    return memcmp(digest, value, MD5_DIGESTSIZE) == 0;
}

/*
**  Count a packet discarded while waiting for a reply.  Returns true if it is
**  to be reported: only the first RADIUS_DISCARD_WARN packets of a wait are,
**  so that a flood of packets does not flood the logs.
*/
static bool
discard_reported(unsigned int *discarded)
{
    (*discarded)++;
    return *discarded <= RADIUS_DISCARD_WARN;
}

/*
**  At the end of a wait, report how many discarded packets were not reported
**  one by one.
*/
static void
report_discarded(unsigned int discarded)
{
    if (discarded == RADIUS_DISCARD_WARN + 1)
        warn("1 more packet discarded");
    else if (discarded > RADIUS_DISCARD_WARN)
        warn("%u more packets discarded", discarded - RADIUS_DISCARD_WARN);
}

/*
**  Wait for a reply to the request sreq sent to the server described by
**  config, during at most RADIUS_TIMEOUT seconds.  Packets that are not a
**  valid reply to that request are discarded (RFC 2865, section 3) and do not
**  stop the wait.  Returns the code of the reply, or -1 on timeout or error.
*/
static int
wait_reply(int sock, sending_t *sreq, rad_config_t *config)
{
    unsigned char reply[RADIUS_MAX_PACKET];
    struct sockaddr_in sinf;
    socklen_t slen;
    struct timeval now, end, tmout;
    fd_set rdfds;
    ssize_t got;
    size_t length, ma;
    int status;
    unsigned int discarded = 0;

    gettimeofday(&end, NULL);
    end.tv_sec += RADIUS_TIMEOUT;
    while (1) {
        gettimeofday(&now, NULL);
        if (now.tv_sec > end.tv_sec
            || (now.tv_sec == end.tv_sec && now.tv_usec >= end.tv_usec))
            break;
        tmout.tv_sec = end.tv_sec - now.tv_sec;
        tmout.tv_usec = end.tv_usec - now.tv_usec;
        if (tmout.tv_usec < 0) {
            tmout.tv_sec--;
            tmout.tv_usec += 1000000;
        }
        FD_ZERO(&rdfds);
        FD_SET(sock, &rdfds);
        status = select(sock + 1, &rdfds, NULL, NULL, &tmout);
        if (status < 0) {
            if (errno == EINTR)
                continue;
            syswarn("cannot select");
            report_discarded(discarded);
            return -1;
        } else if (status == 0)
            break;

        slen = sizeof(sinf);
        got = recvfrom(sock, reply, sizeof(reply), 0,
                       (struct sockaddr *) &sinf, &slen);
        if (got < 0) {
            if (errno == EINTR)
                continue;
            syswarn("cannot recvfrom");
            report_discarded(discarded);
            return -1;
        }
        if (!config->ignore_source) {
            if (sinf.sin_addr.s_addr != sreq->sinr.sin_addr.s_addr
                || (sinf.sin_port != sreq->sinr.sin_port)) {
                if (discard_reported(&discarded))
                    warn("received unexpected UDP packet from %s:%d",
                         inet_ntoa(sinf.sin_addr), ntohs(sinf.sin_port));
                continue;
            }
        }

        /* Octets received beyond the Length field are padding.  As the
           packet fits in the buffer, the length is at most the maximum
           length of a RADIUS packet. */
        if (got < RADIUS_HEADER_LEN) {
            if (discard_reported(&discarded))
                warn("received short RADIUS header");
            continue;
        }
        length = (reply[2] << 8) | reply[3];
        if (length < RADIUS_HEADER_LEN || length > (size_t) got) {
            if (discard_reported(&discarded))
                warn("received badly-sized packet");
            continue;
        }
        if (reply[1] != sreq->packet[1]) {
            if (discard_reported(&discarded))
                warn("received reply with unexpected identifier");
            continue;
        }
        if (!reply_authentic(config->secret, sreq->packet + 4, reply,
                             length)) {
            if (discard_reported(&discarded))
                warn("checksum didn't match");
            continue;
        }
        if (!reply_attributes_valid(reply, length, &ma)) {
            if (discard_reported(&discarded))
                warn("received packet with malformed attributes");
            continue;
        }
        if (ma == 0 && config->require_ma) {
            if (discard_reported(&discarded))
                warn("received packet without Message-Authenticator");
            continue;
        }
        if (ma != 0
            && !reply_ma_valid(config->secret, sreq->packet + 4, reply, length,
                               ma)) {
            if (discard_reported(&discarded))
                warn("Message-Authenticator didn't match");
            continue;
        }
        switch (reply[0]) {
        case PW_AUTHENTICATION_ACK:
        case PW_AUTHENTICATION_REJECT:
        case PW_ACCESS_CHALLENGE:
            report_discarded(discarded);
            return reply[0];
        default:
            if (discard_reported(&discarded))
                warn("received packet with unexpected code %d", reply[0]);
            continue;
        }
    }
    report_discarded(discarded);
    warn("timeout talking to remote radius server %s:%d",
         inet_ntoa(sreq->sinr.sin_addr), ntohs(sreq->sinr.sin_port));
    return -1;
}

/*
**  Open a socket on the first attempt to use a local address.  Share it
**  with other requests from that address and keep it for retransmissions
**  so that the source port stays the same.
*/
static int
reply_socket(sending_t *requests, sending_t *request)
{
    sending_t *r;
    int sock;

    if (request->sock >= 0)
        return request->sock;
    for (r = requests; r != request; r = r->next)
        if (r->sock >= 0
            && r->sinl.sin_addr.s_addr == request->sinl.sin_addr.s_addr)
            return r->sock;

    sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (sock < 0) {
        syswarn("cannot build reply socket");
        return -1;
    }
    if (sock >= FD_SETSIZE) {
        warn("RADIUS socket descriptor too large for select");
        close(sock);
        return -1;
    }
    if (bind(sock, (struct sockaddr *) &request->sinl, sizeof(request->sinl))
        < 0) {
        syswarn("cannot bind reply socket to %s",
                inet_ntoa(request->sinl.sin_addr));
        close(sock);
        return -1;
    }
    request->sock = sock;
    return sock;
}

static int
rad_auth(rad_config_t *radconfig, char *uname, char *pass)
{
    char hostname[SMBUF];
    struct sockaddr_in sinl;
    int sock;
    struct hostent *hent;
    char *name;
    size_t namelen, passlen, hiddenlen, ma;
    unsigned char hidden[RADIUS_MAX_PASSWORD];
    unsigned char random_data[1 + AUTH_VECTOR_LEN];
    unsigned char digest[MD5_DIGESTSIZE];
    uint32_t nvalue;
    bool ok;
    int authtries = 3; /* number of times to try reaching the radius server */
    rad_config_t *config;
    sending_t *reqtop, *sreq, *new;
    int code;
    int usable = 0; /* number of servers with a request */

    /* set up the linked list */
    config = radconfig;

    if (config == NULL) {
        warn("no configuration file");
        return (-2);
    } else {
        /* setting sreq to NULL guarantees reqtop will be properly set later */
        sreq = NULL;
        reqtop = NULL;
    }

    /* The User-Password attribute holds at most 128 octets. */
    passlen = strlen(pass);
    if (passlen > RADIUS_MAX_PASSWORD) {
        warn("password too long (%lu octets, the maximum is %d)",
             (unsigned long) passlen, RADIUS_MAX_PASSWORD);
        return (-2);
    }

    while (config != NULL) {
        new = xcalloc(1, sizeof(sending_t));
        new->sock = -1;

        if (sreq == NULL) {
            reqtop = new;
            sreq = new;
        } else {
            sreq->next = new;
            sreq = sreq->next;
        }

        /* first, build the sockaddrs */
        memset(&sinl, '\0', sizeof(sinl));
        memset(&sreq->sinr, '\0', sizeof(sreq->sinr));
        sinl.sin_family = AF_INET;
        sreq->sinr.sin_family = AF_INET;
        if (config->lochost == NULL) {
            if (gethostname(hostname, sizeof(hostname)) != 0) {
                syswarn("cannot get local hostname");
                free_requests(reqtop);
                return (-2);
            }
            config->lochost = xstrdup(hostname);
        }
        if (config->lochost) {
            if (inet_aton(config->lochost, &sinl.sin_addr) != 1) {
                if ((hent = gethostbyname(config->lochost)) == NULL) {
                    warn("cannot gethostbyname lochost %s", config->lochost);
                    free_requests(reqtop);
                    return (-2);
                }
                memcpy(&sinl.sin_addr.s_addr, hent->h_addr,
                       sizeof(struct in_addr));
            }
        }
        if (inet_aton(config->radhost, &sreq->sinr.sin_addr) != 1) {
            if ((hent = gethostbyname(config->radhost)) == NULL) {
                warn("cannot gethostbyname radhost %s", config->radhost);
                free_requests(reqtop);
                return (-2);
            }
            memcpy(&sreq->sinr.sin_addr.s_addr, hent->h_addr_list[0],
                   sizeof(struct in_addr));
        }

        if (config->radport)
            sreq->sinr.sin_port = htons(config->radport);
        else
            sreq->sinr.sin_port = htons(PW_AUTH_UDP_PORT);

        /* Use a fresh identifier and Request Authenticator for each server. */
        if (getentropy(random_data, sizeof(random_data)) < 0) {
            syswarn("cannot obtain random data for RADIUS request");
            free_requests(reqtop);
            return (-2);
        }
        sreq->packet[0] = PW_AUTHENTICATION_REQUEST;
        sreq->packet[1] = random_data[0];
        memcpy(sreq->packet + 4, random_data + 1, AUTH_VECTOR_LEN);
        sreq->length = RADIUS_HEADER_LEN;

        /* reserve room for the Message-Authenticator, sent first as advised
           against forged replies (CVE-2024-3596) and set once the packet is
           built */
        memset(digest, '\0', sizeof(digest));
        ma = sreq->length + 2;
        add_attribute(sreq, PW_MESSAGE_AUTHENTICATOR, digest, sizeof(digest));

        /* bracket the username in the configured prefix/suffix */
        name = concat(config->prefix != NULL ? config->prefix : "", uname,
                      (!strchr(uname, '@') && config->suffix != NULL)
                          ? config->suffix
                          : "",
                      (char *) 0);
        namelen = strlen(name);
        ok = add_attribute(sreq, PW_USER_NAME, name, namelen);
        free(name);
        if (!ok) {
            warn("username too long for server %s (%lu octets with prefix and "
                 "suffix, the maximum is %d), skipping it",
                 config->radhost, (unsigned long) namelen,
                 RADIUS_MAX_ATTR - 2);
            sreq->length = 0;
            config = config->next;
            continue;
        }

        /* set the password, null padded to a multiple of 16 octets, and
           "encrypt" it */
        hiddenlen = (passlen + 15) / 16 * 16;
        if (hiddenlen == 0)
            hiddenlen = 16;
        memset(hidden, '\0', sizeof(hidden));
        memcpy(hidden, pass, passlen);
        hide_password(hidden, hiddenlen, config->secret, sreq->packet + 4);
        ok = add_attribute(sreq, PW_PASSWORD, hidden, hiddenlen);

        /* Add NAS_PORT and NAS_IP_ADDRESS into request */
        if ((nvalue = config->locport) == 0)
            nvalue = RADIUS_LOCAL_PORT;
        nvalue = htonl(nvalue);
        ok = ok && add_attribute(sreq, RAD_NAS_PORT, &nvalue, sizeof(nvalue));
        ok = ok
             && add_attribute(sreq, RAD_NAS_IP_ADDRESS, &sinl.sin_addr.s_addr,
                              sizeof(struct in_addr));

        /* we're only doing authentication */
        nvalue = htonl(PW_SERVICE_AUTH_ONLY);
        ok = ok
             && add_attribute(sreq, PW_SERVICE_TYPE, &nvalue, sizeof(nvalue));
        if (!ok) {
            warn("cannot build RADIUS request for server %s, skipping it",
                 config->radhost);
            sreq->length = 0;
            config = config->next;
            continue;
        }

        /* filled in the data, now we know what the actual length is. */
        sreq->packet[2] = (sreq->length >> 8) & 0xff;
        sreq->packet[3] = sreq->length & 0xff;

        /* sign the request (RFC 3579, section 3.2) */
        hmac_md5(config->secret, sreq->packet, sreq->length, digest);
        memcpy(sreq->packet + ma, digest, sizeof(digest));

        sreq->sinl = sinl;
        usable++;

        /* Go to the next record in the list */
        config = config->next;
    }
    memset(hidden, '\0', sizeof(hidden));
    if (usable == 0) {
        warn("cannot build a request for any RADIUS server");
        free_requests(reqtop);
        return (-2);
    }

    for (; authtries > 0; authtries--) {
        for (config = radconfig, sreq = reqtop; sreq != NULL;
             config = config->next, sreq = sreq->next) {
            /* skip the servers whose request could not be built */
            if (sreq->length == 0)
                continue;

            sock = reply_socket(reqtop, sreq);
            if (sock < 0) {
                sreq->length = 0;
                continue;
            }

            /* send out the packet and wait for reply. */
            if (sendto(sock, sreq->packet, sreq->length, 0,
                       (struct sockaddr *) &sreq->sinr,
                       sizeof(struct sockaddr_in))
                < 0) {
                syswarn("cannot send auth_reg");
                free_requests(reqtop);
                return (-1);
            }

            code = wait_reply(sock, sreq, config);
            if (code < 0)
                continue;

            /* FINALLY!  Got back a known-good packet.  See if we're in. */
            free_requests(reqtop);
            return (code == PW_AUTHENTICATION_ACK) ? 0 : -1;
        }
    }
    free_requests(reqtop);
    warn("cannot talk to any remote radius servers");
    return (-2);
}


int
main(int argc, char *argv[])
{
    int opt;
    int havefile, haveother;
    struct auth_info *authinfo;
    rad_config_t radconfig;
    int retval;
    char *radius_config;

    message_program_name = "radius";

    if (!innconf_read(NULL))
        exit(1);

    memset(&radconfig, '\0', sizeof(rad_config_t));
    haveother = havefile = 0;

    while ((opt = getopt(argc, argv, "f:h")) != -1) {
        switch (opt) {
        case 'f':
            if (haveother)
                die("-f flag after another flag");
            if (!havefile) {
                /* override the standard config completely if the user
                 * specifies an alternate config file */
                memset(&radconfig, '\0', sizeof(rad_config_t));
                havefile = 1;
            }
            read_config(optarg, &radconfig);
            break;
        case 'h':
            printf("Usage: radius [-h] [-f config]\n");
            exit(0);
        }
    }
    if (argc != optind)
        exit(2);
    if (!havefile) {
        radius_config = concatpath(innconf->pathetc, INN_PATH_RADIUS_CONFIG);
        read_config(radius_config, &radconfig);

        free(radius_config);
    }

    authinfo = get_auth_info(stdin);
    if (authinfo == NULL)
        die("failed getting auth info");
    if (authinfo->username[0] == '\0')
        die("empty username");

    /* got username and password, check that they're valid */

    retval = rad_auth(&radconfig, authinfo->username, authinfo->password);
    if (retval == -1)
        die("user %s password doesn't match", authinfo->username);
    else if (retval == -2)
        /* couldn't talk to the radius server..  output logged above. */
        exit(1);
    else if (retval != 0)
        die("unexpected return code from authentication function: %d", retval);

    /* radius password matches! */
    print_user(authinfo->username);
    exit(0);
}
