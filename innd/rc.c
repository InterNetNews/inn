/*
**  Routines for the remote connect channel.  Create an Internet stream
**  socket that processes connect to.  If the incoming site is not one of
**  our feeds, then we optionally pass the connection off to the standard
**  NNTP daemon.
*/

#include "portable/system.h"

#include "portable/socket.h"
#include <errno.h>
#include <netdb.h>

#include "../lib/feed.h"
#include "inn/fdflag.h"
#include "inn/innconf.h"
#include "inn/network-innbind.h"
#include "inn/network.h"
#include "inn/vector.h"
#include "innd.h"

#define TEST_CONFIG(a, b)                                             \
    {                                                                 \
        b = ((peer_params.Keysetbit & (1 << a)) != 0) ? true : false; \
    }

#define SET_CONFIG(a)                      \
    {                                      \
        peer_params.Keysetbit |= (1 << a); \
    }

/*
**  A remote host has an address and a password.
*/
typedef struct _REMOTEHOST {
    char *Label;                     /* Peer label */
    char *Name;                      /* Hostname */
    struct sockaddr_storage Address; /* List of ip addresses */
    char *Password;                  /* Optional password */
    char *Identd;                    /* Optional identd */
    bool Streaming;                  /* Streaming allowed ? */
    bool Skip;                       /* Skip this peer ? */
    bool Ignore;                     /* Ignore articles sent by this peer? */
    bool ResendId;                   /* Send deferral responses? */
    bool List;                       /* LIST command allowed? */
    bool RequireTLS;                 /* Require encrypted transit? */
    bool Xbatch;                     /* XBATCH command allowed? */
    int MaxCnx;                      /* Max connections (per peer) */
    char **Patterns;                 /* List of groups allowed */
    char *Pattern;                   /* List of groups allowed (string) */
    int HoldTime;  /* Hold time before disconnect over MaxCnx */
    int Keysetbit; /* Bit to check duplicated key */
} REMOTEHOST;

typedef struct _REMOTEHOST_DATA {
    int key;     /* Key (as defined in the _Keywords enum) */
    int type;    /* Type of the value (see _Type enum) */
    char *value; /* Value */
} REMOTEHOST_DATA;

typedef struct _REMOTETABLE {
    struct sockaddr_storage Address;
    time_t Expires;
} REMOTETABLE;

static char *RCnnrpd = NULL;
static char *RCnntpd = NULL;
static CHANNEL **RCchan;
static unsigned int chanlimit;
static REMOTEHOST_DATA *RCpeerlistfile;
static REMOTEHOST *RCpeerlist;
static int RCnpeerlist;
static char RCbuff[BIG_BUFFER];

#define PEER      "peer"
#define GROUP     "group"
#define HOSTNAME  "hostname:"
#define STREAMING "streaming:"
#define MAX_CONN  "max-connections:"
#define PASSWORD  "password:"
#define IDENTD    "identd:"
#define PATTERNS  "patterns:"
#define SKIP      "skip:"
#define IGNORE    "ignore:"
#define RESENDID  "resendid:"
#define HOLD_TIME "hold-time:"
#define LIST      "list:"
#define REQ_TLS   "require-tls:"
#define XBATCH    "xbatch:"

typedef enum {
    K_END,
    K_BEGIN_PEER,
    K_BEGIN_GROUP,
    K_END_PEER,
    K_END_GROUP,
    K_STREAM,
    K_HOSTNAME,
    K_MAX_CONN,
    K_PASSWORD,
    K_IDENTD,
    K_PATTERNS,
    K_SKIP,
    K_IGNORE,
    K_RESENDID,
    K_HOLD_TIME,
    K_LIST,
    K_TLS,
    K_XBATCH
} _Keywords;

typedef enum {
    T_STRING,
    T_BOOLEAN,
    T_INTEGER
} _Types;

#define GROUP_NAME       "%s can't get group name in %s line %d"
#define PEER_IN_PEER     "%s peer can't contain peer in %s line %d"
#define PEER_NAME        "%s can't get peer name in %s line %d"
#define LEFT_BRACE       "%s '{' expected in %s line %d"
#define RIGHT_BRACE      "%s '}' unexpected line %d in %s"
#define INCOMPLETE_PEER  "%s incomplete peer (%s) in %s line %d"
#define INCOMPLETE_GROUP "%s incomplete group (%s) in %s line %d"
#define MUST_BE_BOOL     "%s Must be 'true' or 'false' in %s line %d"
#define MUST_BE_INT      "%s Must be an integer value in %s line %d"
#define DUPLICATE_KEY    "%s duplicate key in %s line %d"

/*
** Stuff needed for limiting incoming connects.
*/
static char RCterm[] = "\r\n";
static REMOTETABLE remotetable[REMOTETABLESIZE];
static int remotecount;
static int remotefirst;

/*
 * Check that the client has the right identd. Return true if is the
 * case, false, if not.
 */
static bool
GoodIdent(int fd, char *identd)
{
#define PORT_IDENTD 113
    char IDENTuser[80];
    struct sockaddr *s_local;
    struct sockaddr *s_distant = NULL;
    int ident_fd;
    socklen_t local_len, distant_len;
    int port1, port2;
    ssize_t lu;
    char buf[80], *buf2;

    if (identd[0] == '\0')
        return true;

    s_local = xmalloc(sizeof(struct sockaddr_storage));
    local_len = sizeof(struct sockaddr_storage);
    if ((getsockname(fd, s_local, &local_len)) < 0) {
        syslog(L_ERROR, "can't do getsockname for identd");
        goto fail;
    }
    s_distant = xmalloc(sizeof(struct sockaddr_storage));
    distant_len = sizeof(struct sockaddr_storage);
    if ((getpeername(fd, s_distant, &distant_len)) < 0) {
        syslog(L_ERROR, "can't do getpeername for identd");
        goto fail;
    }
#ifdef HAVE_INET6
    if (s_local->sa_family == AF_INET6) {
        port1 = ntohs(((struct sockaddr_in6 *) (void *) s_local)->sin6_port);
        port2 = ntohs(((struct sockaddr_in6 *) (void *) s_distant)->sin6_port);
        ((struct sockaddr_in6 *) (void *) s_local)->sin6_port = 0;
        ((struct sockaddr_in6 *) (void *) s_distant)->sin6_port =
            htons(PORT_IDENTD);
        ident_fd = socket(PF_INET6, SOCK_STREAM, 0);
    } else
#endif
        if (s_local->sa_family == AF_INET) {
        port1 = ntohs(((struct sockaddr_in *) (void *) s_local)->sin_port);
        port2 = ntohs(((struct sockaddr_in *) (void *) s_distant)->sin_port);
        ((struct sockaddr_in *) (void *) s_local)->sin_port = 0;
        ((struct sockaddr_in *) (void *) s_distant)->sin_port =
            htons(PORT_IDENTD);
        ident_fd = socket(PF_INET, SOCK_STREAM, 0);
    } else {
        syslog(L_ERROR, "Bad address family: %d", s_local->sa_family);
        goto fail;
    }
    if (ident_fd < 0) {
        syslog(L_ERROR, "can't open socket for identd (%m)");
        goto fail;
    }
    if (bind(ident_fd, s_local, local_len) < 0) {
        syslog(L_ERROR, "can't bind socket for identd (%m)");
        close(ident_fd);
        goto fail;
    }
    if (connect(ident_fd, s_distant, distant_len) < 0) {
        syslog(L_ERROR, "can't connect to identd (%m)");
        close(ident_fd);
        goto fail;
    }
    free(s_local);
    free(s_distant);

    snprintf(buf, sizeof(buf), "%d,%d\r\n", port2, port1);
    if (write(ident_fd, buf, strlen(buf)) < (ssize_t) strlen(buf)) {
        syslog(L_ERROR, "error writing to ident server: %m");
        close(ident_fd);
        return false;
    }
    memset(buf, 0, 80);
    lu = read(ident_fd, buf, 79); /* pas encore parfait ("not yet perfect"?) */
    if (lu < 0) {
        syslog(L_ERROR, "error reading from ident server: %m");
        close(ident_fd);
        return false;
    }
    buf[lu] = '\0';
    if ((lu > 0) && (strstr(buf, "ERROR") == NULL)
        && ((buf2 = strrchr(buf, ':')) != NULL)) {
        buf2++;
        while (*buf2 == ' ')
            buf2++;
        strlcpy(IDENTuser, buf2, sizeof(IDENTuser));
        buf2 = strchr(IDENTuser, '\r');
        if (!buf2)
            buf2 = strchr(IDENTuser, '\n');
        if (buf2)
            *buf2 = '\0';
    } else
        strlcpy(IDENTuser, "UNKNOWN", sizeof(IDENTuser));
    close(ident_fd);

    return strcmp(identd, IDENTuser) == 0;

fail:
    if (s_local != NULL)
        free(s_local);
    if (s_distant != NULL)
        free(s_distant);
    return false;
}

/*
 * Split text into comma-separated fields.  Return an allocated
 * NULL-terminated array of the fields within the modified argument that
 * the caller is expected to save or free.  We don't use strchr() since
 * the text is expected to be either relatively short or "comma-dense."
 * (This function is different from CommaSplit because spaces are allowed
 * and removed here)
 */

static char **
RCCommaSplit(char *text)
{
    int i;
    char *p;
    char *q;
    char *r;
    char **av;
    char **save;

    /* How much space do we need? */
    for (i = 2, p = text, q = r = xstrdup(text); *p; p++) {
        if (*p != ' ' && *p != '\t' && *p != '\n')
            *q++ = *p;
        if (*p == ',')
            i++;
    }
    *q = '\0';
    free(text);
    for (text = r, av = save = xmalloc(i * sizeof(char *)), *av++ = p = text;
         *p;)
        if (*p == ',') {
            *p++ = '\0';
            *av++ = p;
        } else
            p++;
    *av = NULL;
    return save;
}

/*
**  See if the site properly entered the password.
*/
bool
RCauthorized(CHANNEL *cp, char *pass)
{
    REMOTEHOST *rp;
    int i;
    char addr[INET6_ADDRSTRLEN];

    network_sockaddr_sprint(addr, sizeof(addr),
                            (struct sockaddr *) &cp->Address);
    for (rp = RCpeerlist, i = RCnpeerlist; --i >= 0; rp++)
        if (network_sockaddr_equal((struct sockaddr *) &cp->Address,
                                   (struct sockaddr *) &rp->Address)) {
            if (rp->Password[0] == '\0' || strcmp(pass, rp->Password) == 0)
                return true;
            warn("%s (%s) bad_auth", rp->Label, addr);
            return false;
        }

    /* Not found in our table; this can't happen. */
    if (!AnyIncoming)
        warn("%s not_found", addr);

    /* Anonymous hosts should not authenticate. */
    return false;
}

/*
**  See if a host is limited or not.
*/
bool
RCnolimit(CHANNEL *cp)
{
    REMOTEHOST *rp;
    int i;

    for (rp = RCpeerlist, i = RCnpeerlist; --i >= 0; rp++)
        if (network_sockaddr_equal((struct sockaddr *) &cp->Address,
                                   (struct sockaddr *) &rp->Address))
            return !rp->MaxCnx;

    /* Not found in our table; this can't happen. */
    return false;
}

/*
**  Return the limit (max number of connections) for a host.
*/
int
RClimit(CHANNEL *cp)
{
    REMOTEHOST *rp;
    int i;

    for (rp = RCpeerlist, i = RCnpeerlist; --i >= 0; rp++)
        if (network_sockaddr_equal((struct sockaddr *) &cp->Address,
                                   (struct sockaddr *) &rp->Address))
            return rp->MaxCnx;
    /* Not found in our table; this can't happen. */
    return RemoteLimit;
}


/*
**  Called when input is ready to read.  Shouldn't happen.
*/
static void
RCrejectreader(CHANNEL *cp)
{
    char addr[INET6_ADDRSTRLEN];

    network_sockaddr_sprint(addr, sizeof(addr),
                            (struct sockaddr *) &cp->Address);
    warn("%s internal RCrejectreader (%s)", LogName, addr);
}


/*
**  Write-done function for rejects.
*/
static void
RCrejectwritedone(CHANNEL *cp)
{
    switch (cp->State) {
    default:
        syslog(L_ERROR, "%s internal RCrejectwritedone state %u", CHANname(cp),
               cp->State);
        break;
    case CSwritegoodbye:
        CHANclose(cp, CHANname(cp));
        break;
    }
}


/*
**  Hand off a descriptor to NNRPD.
*/
void
RChandoff(int fd, HANDOFF h)
{
    const char **argv;
    char buff[SMBUF];
    int i;
    unsigned int j;
    struct vector *flags;

    flags = vector_split_space(innconf->nnrpdflags, NULL);
    argv = xmalloc((flags->count + 6) * sizeof(char *));

    if (RCnnrpd == NULL)
        RCnnrpd = concatpath(innconf->pathbin, "nnrpd");
    if (RCnntpd == NULL)
        RCnntpd = concatpath(innconf->pathbin, "nnrpd");
#if defined(SOL_SOCKET) && defined(SO_KEEPALIVE)
    /* Set KEEPALIVE to catch broken socket connections. */
    i = 1;
    if (setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, (char *) &i, sizeof i) < 0)
        syslog(L_ERROR, "fd %d cant setsockopt(KEEPALIVE) %m", fd);
#endif /* defined(SOL_SOCKET) && defined(SO_KEEPALIVE) */

    if (!fdflag_nonblocking(fd, false))
        syslog(L_ERROR, "%s cant nonblock %d in RChandoff %m", LogName, fd);
    switch (h) {
    default:
        syslog(L_ERROR, "%s internal RChandoff %d type %u", LogName, fd, h);
        goto fallthroughHOnnrpd;
    case HOnnrpd:
    fallthroughHOnnrpd:
        argv[0] = RCnnrpd;
        break;
    case HOnntpd:
        argv[0] = RCnntpd;
        break;
    }
    argv[1] = "-s                                                ";
    i = 2;
    if (NNRPReason) {
        snprintf(buff, sizeof(buff), "-r%s", NNRPReason);
        argv[i++] = buff;
    }
    if (NNRPTracing)
        argv[i++] = "-t";

    for (j = 0; j < flags->count; j++) {
        argv[i++] = flags->strings[j];
    }
    argv[i] = NULL;

    /* Call NNRP; don't send back a QUIT message if Spawn fails since
     * that's a major error we want to find out about quickly. */
    Spawn(innconf->nicekids, fd, fd, fd, (char *const *) argv);
    vector_free(flags);
    free(argv);
}


/*
**  Read function.  Accept the connection and either create an NNTP channel
**  or spawn an nnrpd to handle it.
*/
static void
RCreader(CHANNEL *cp)
{
    int fd;
    struct sockaddr_storage remote;
    socklen_t size;
    unsigned int j;

    for (j = 0; j < chanlimit; j++) {
        if (RCchan[j] == cp) {
            break;
        }
    }
    if (j == chanlimit) {
        syslog(L_ERROR, "%s internal RCreader wrong channel %p", LogName,
               (void *) cp);
        return;
    }

    /* Get the connection. */
    size = sizeof remote;
    if ((fd = accept(cp->fd, (struct sockaddr *) &remote, &size)) < 0) {
        CHANacceptfailed(cp, "RCreader");
        return;
    }

    RCaccept(fd, &remote);
}

/* Set up an accepted connection using the peer's incoming.conf entry. */
void
RCaccept(int fd, const struct sockaddr_storage *remote)
{
    int i = 0;
    REMOTEHOST *rp;
    CHANNEL *new;
    char *name;
    long reject_val = 0;
    char *reject_message;
    int count;
    int found;
    time_t now;
    CHANNEL tempchan;
    char buff[SMBUF];
    char addr[INET6_ADDRSTRLEN];
#ifdef HAVE_FEED_TLS
    bool feed_tls = false;
#endif

    if (!CHANaccept(fd, "RCreader"))
        return;

    for (rp = RCpeerlist, i = RCnpeerlist; i > 0; rp++, i--)
        if (network_sockaddr_equal((struct sockaddr *) &rp->Address,
                                   (const struct sockaddr *) remote))
            break;
    if (i == 0)
        rp = NULL;
    name = rp == NULL ? NULL : rp->Name;

#ifdef HAVE_FEED_TLS
    if (innconf->feedtlsport != 0) {
        struct sockaddr_storage local;
        socklen_t len = sizeof(local);

        /* Classify socket-activated listeners the same way as our own.
           Only admitted peers within the connection limits below may
           consume a TLS handshake. */
        if (getsockname(fd, (struct sockaddr *) &local, &len) < 0) {
            close(fd);
            return;
        }
        if (network_sockaddr_port((const struct sockaddr *) &local)
            == innconf->feedtlsport) {
            if (rp == NULL ? !AnyIncoming : rp->Skip) {
                close(fd);
                return;
            }
            feed_tls = true;
        }
    }
#endif

    /* If RemoteTimer is not zero, then check the limits on incoming
       connections on a total and per host basis.

       The incoming connection table is fixed at 128 entries to make
       calculating the index easy (i + 1) & 7, and to be pretty sure that you
       won't run out of space.  The table is used as a ring with new entries
       being added to the end (wrapping around) and expired entries being
       deleted from the front (again wrapping around).  It is doubtful that
       you will ever use even half of the table.

       There are three parameters controlling the use of the table not
       counting the starting index and count:

           H = per host incoming connects per X seconds allowed
           T = total incoming connects per X seconds allowed
           X = number of seconds to remember a successful connect

       First, one pass is made over the live entries deleting any that are
       over X seconds old.  If the entry hasn't expired, compare the incoming
       connection's host address with the entry's host address.  If equal,
       increment the "found" counter.

       Second, if the number of entries now in the table is equal to the T
       parameter, reject the connection with a message indicating that the
       server is overloaded.

       Third, if the number of entries now in the table which match the
       incoming connection's host address is equal to the H parameter, reject
       the connection.

       Finally, if neither rejection happened, add the entry to the table, and
       continue on as a normal connect. */
    memcpy(&tempchan.Address, remote, sizeof(tempchan.Address));
    reject_message = NULL;
    if (RemoteTimer != 0) {
        now = CHANtick();
        i = remotefirst;
        count = remotecount;
        found = 0;
        while (count--) {
            if (remotetable[i].Expires < now) {
                remotecount--;
                remotefirst = (remotefirst + 1) & (REMOTETABLESIZE - 1);
                i = (i + 1) & (REMOTETABLESIZE - 1);
                continue;
            }
            if (network_sockaddr_equal(
                    (struct sockaddr *) &remotetable[i].Address,
                    (const struct sockaddr *) remote))
                found++;
            i = (i + 1) & (REMOTETABLESIZE - 1);
        }
        if (remotecount == RemoteTotal) {
            reject_val = NNTP_FAIL_TERMINATING;
            xasprintf(&reject_message, "%d Server overloaded, try later",
                      NNTP_FAIL_TERMINATING);
        } else if (found >= RemoteLimit && !RCnolimit(&tempchan)) {
            reject_val = NNTP_FAIL_TERMINATING;
            xasprintf(&reject_message,
                      "%d Connection rejected, you're making too"
                      " many connects per minute",
                      NNTP_FAIL_TERMINATING);
        } else {
            i = (remotefirst + remotecount) & (REMOTETABLESIZE - 1);
            memcpy(&remotetable[i].Address, remote,
                   sizeof(remotetable[i].Address));
            remotetable[i].Expires = now + RemoteTimer;
            remotecount++;
        }
    }

    /*
    ** Create a reject channel to reject the connection.  This is done
    ** to avoid a call to fork.
    */
    if (reject_message != NULL) {
        new = CHANcreate(fd, CTreject, CSwritegoodbye, RCrejectreader,
                         RCrejectwritedone);
        memcpy(&remotetable[i].Address, remote,
               sizeof(remotetable[i].Address));
        /* Use cp->Rejected for the response code in CHANclose. */
        new->Rejected = reject_val;
        RCHANremove(new);
#ifdef HAVE_FEED_TLS
        /* Close a feed TLS connection before the handshake, without a
           reply, so that the limits stay cheap. */
        if (feed_tls) {
            CHANclose(new, CHANname(new));
            free(reject_message);
            return;
        }
#endif
        WCHANset(new, reject_message, strlen(reject_message));
        WCHANappend(new, RCterm, strlen(RCterm));
        WCHANadd(new);
        free(reject_message);
        return;
    }

#ifdef HAVE_FEED_TLS
    if (feed_tls && !feed_tls_start(fd, NULL)) {
        close(fd);
        return;
    }
#endif

    /* If not a server, and not allowing anyone, hand him off unless
       not spawning nnrpd in which case we return an error. */
    if (rp != NULL && !rp->Skip) {
        /* We check now the identd if we have to */
        if ((rp->RequireTLS && !feed_encrypted(fd))
            || !GoodIdent(fd, rp->Identd)) {
            if (!rp->RequireTLS && !innconf->noreader && !feed_encrypted(fd)) {
                RChandoff(fd, HOnntpd);
                if (close(fd) < 0)
                    syslog(L_ERROR, "%s cant close %d %m", LogName, fd);
                return;
            } else {
                reject_val = NNTP_ERR_ACCESS;
                xasprintf(&reject_message, "%d Permission denied",
                          NNTP_ERR_ACCESS);
                new = CHANcreate(fd, CTreject, CSwritegoodbye, RCrejectreader,
                                 RCrejectwritedone);
                memcpy(&new->Address, remote, sizeof(new->Address));
                /* Use cp->Rejected for the response code in CHANclose. */
                new->Rejected = reject_val;
                RCHANremove(new);
                WCHANset(new, reject_message, strlen(reject_message));
                WCHANappend(new, RCterm, strlen(RCterm));
                WCHANadd(new);
                free(reject_message);
                return;
            }
        }

        if ((new = NCcreate(fd, rp->Password[0] != '\0', false)) != NULL) {
            new->Streaming = rp->Streaming;
            new->Skip = rp->Skip;
            new->Ignore = rp->Ignore;
            new->ResendId = rp->ResendId;
            new->List = rp->List;
            new->Xbatch = rp->Xbatch;
            new->CanAuthenticate = true; /* Can use AUTHINFO. */
            memcpy(&new->Address, remote, sizeof(new->Address));
            if (CHANadmit(new, rp->Label, rp->MaxCnx, rp->HoldTime)) {
                NCwritereply(new, (char *) NCgreeting);
            } else {
                snprintf(buff, sizeof(buff),
                         "You are limited to %d connection%s", rp->MaxCnx,
                         rp->MaxCnx == 1 ? "" : "s");
                NCwriteshutdown(new, buff);
                syslog(L_NOTICE, "too many connections from %s", rp->Label);
            }
        }
    } else if (AnyIncoming && rp == NULL) {
        if ((new = NCcreate(fd, false, false)) != NULL) {
            NCwritereply(new, (char *) NCgreeting);
        }
    } else if (!innconf->noreader && !feed_encrypted(fd)) {
        RChandoff(fd, HOnntpd);
        if (close(fd) < 0)
            syslog(L_ERROR, "%s cant close %d %m", LogName, fd);
        return;
    } else {
        reject_val = NNTP_ERR_ACCESS;
        xasprintf(&reject_message, "%d Permission denied", NNTP_ERR_ACCESS);
        new = CHANcreate(fd, CTreject, CSwritegoodbye, RCrejectreader,
                         RCrejectwritedone);
        memcpy(&new->Address, remote, sizeof(new->Address));
        /* Use cp->Rejected for the response code in CHANclose. */
        new->Rejected = reject_val;
        RCHANremove(new);
        WCHANset(new, reject_message, strlen(reject_message));
        WCHANappend(new, RCterm, strlen(RCterm));
        WCHANadd(new);
        free(reject_message);
        return;
    }

    if (new != NULL) {
        memcpy(&new->Address, remote, sizeof(new->Address));
        network_sockaddr_sprint(addr, sizeof(addr),
                                (const struct sockaddr *) remote);
        notice("%s connected %d streaming %s", name ? name : addr, new->fd,
               (!StreamingOff && new->Streaming) ? "allowed" : "not allowed");
    }
}


/*
**  Write-done function.  Shouldn't happen.
*/
static void
RCwritedone(CHANNEL *unused UNUSED)
{
    syslog(L_ERROR, "%s internal RCwritedone", LogName);
}

/*
 *  New config file style. Old hosts.nntp and hosts.nntp.nolimit are merged
 *  into one file called incoming.conf (to avoid confusion).
 *  See ../samples/incoming.conf for the new syntax.
 *
 *  Fabien Tassin <fta@sofaraway.org>, 21-Dec-1997.
 */


/*
 * Read something (a word or a double quoted string) from a file.
 */
static char *
RCreaddata(int *num, FILE *F, bool *toolong)
{
    char *p;
    char *s;
    char *t;
    char *word;

    *toolong = false;
    if (*RCbuff == '\0') {
        if (feof(F))
            return (NULL);
        if (fgets(RCbuff, sizeof RCbuff, F) == NULL)
            return (NULL);
        (*num)++;
        if (strlen(RCbuff) == sizeof RCbuff) {
            *toolong = true;
            return (NULL); /* Line too long */
        }
    }
    do {
        /* Ignore blank and comment lines. */
        if ((p = strchr(RCbuff, '\n')) != NULL)
            *p = '\0';
        if ((p = strchr(RCbuff, '#')) != NULL) {
            if (p == RCbuff || (p > RCbuff && *(p - 1) != '\\'))
                *p = '\0';
        }
        for (p = RCbuff; *p == ' ' || *p == '\t'; p++)
            ;
        if (*p == '\0' && !feof(F)) {
            if (fgets(RCbuff, sizeof RCbuff, F) == NULL)
                return (NULL);
            (*num)++;
            if (strlen(RCbuff) == sizeof RCbuff) {
                *toolong = true;
                return (NULL); /* Line too long */
            }
            continue;
        }
        break;
    } while (!feof(F));

    if (*p == '"') { /* double quoted string ? */
        p++;
        do {
            for (t = p; (*t != '"' || *(t - 1) == '\\') && *t != '\0'; t++)
                ;
            if (*t == '\0') {
                *t++ = '\n';
                if (fgets(t, sizeof RCbuff - strlen(RCbuff), F) == NULL)
                    return (NULL);
                (*num)++;
                if (strlen(RCbuff) == sizeof RCbuff) {
                    *toolong = true;
                    return (NULL); /* Line too long */
                }
                if ((s = strchr(t, '\n')) != NULL)
                    *s = '\0';
            } else
                break;
        } while (!feof(F));
        *t++ = '\0';
    } else {
        for (t = p; *t != ' ' && *t != '\t' && *t != '\0'; t++)
            ;
        if (*t != '\0')
            *t++ = '\0';
    }
    if (*p == '\0' && feof(F))
        return (NULL);
    word = xstrdup(p);
    for (p = RCbuff; *t != '\0'; t++)
        *p++ = *t;
    *p = '\0';

    return (word);
}

/*
 *  Add all data into RCpeerlistfile.
 */
static void
RCadddata(REMOTEHOST_DATA **d, int *count, int Key, int Type, char *Value)
{
    (*d)[*count].key = Key;
    (*d)[*count].type = Type;
    (*d)[*count].value = Value;
    (*count)++;
    *d = xrealloc(*d, (*count + 1) * sizeof(REMOTEHOST_DATA));
}

/*
**  Read in the file listing the hosts we take news from, and fill in the
**  global list of their Internet addresses.  A host can have multiple
**  addresses, so we take care to add all of them to the list.
*/
static void
RCreadfile(REMOTEHOST_DATA **data, REMOTEHOST **list, int *count,
           char *filename)
{
    static char NOPASS[] = "";
    static char NOIDENTD[] = "";
    FILE *F;
    char *p;
    char **q;
    char **r;
    int i;
    int j;
    int linecount;
    int infocount;
    int groupcount;
    int maxgroup;
    REMOTEHOST *rp;
    char *word;
    REMOTEHOST *groups;
    REMOTEHOST *group_params = NULL;
    REMOTEHOST peer_params;
    REMOTEHOST default_params;
    bool flag, bit, toolong;
#ifndef HAVE_UNIX_DOMAIN_SOCKETS
    const struct addrinfo local_hints = {.ai_family = AF_INET,
                                         .ai_flags = AI_NUMERICHOST};
    struct addrinfo *ai;
    int ret;
#endif

    memset(&peer_params, 0, sizeof(peer_params));
    *RCbuff = '\0';
    if (*list) {
        for (rp = *list, i = *count; --i >= 0; rp++) {
            free(rp->Name);
            free(rp->Label);
            free(rp->Password);
            free(rp->Identd);
            if (rp->Patterns) {
                free(rp->Patterns[0]);
                free(rp->Patterns);
            }
        }
        free(*list);
        *list = NULL;
        *count = 0;
    }
    if (*data) {
        for (i = 0; (*data)[i].key != K_END; i++)
            if ((*data)[i].value != NULL)
                free((*data)[i].value);
        free(*data);
        *data = NULL;
    }

    *count = 0;
    maxgroup = 0;
    /* Open the server file. */
    if ((F = Fopen(filename, "r", TEMPORARYOPEN)) == NULL) {
        syslog(L_FATAL, "%s cant read %s: %m", LogName, filename);
        exit(1);
    }

    *data = xmalloc(sizeof(REMOTEHOST_DATA));
    rp = *list = xmalloc(sizeof(REMOTEHOST));

#if !defined(HAVE_UNIX_DOMAIN_SOCKETS)
    ret = getaddrinfo("127.0.0.1", NULL, &local_hints, &ai);
    if (ret != 0)
        die("%s cant getaddrinfo 127.0.0.1: %s", LogName, gai_strerror(ret));
    memcpy(&rp->Address, ai->ai_addr, ai->ai_addrlen);
    freeaddrinfo(ai);
    rp->Name = xstrdup("localhost");
    rp->Label = xstrdup("localhost");
    rp->Password = xstrdup(NOPASS);
    rp->Identd = xstrdup(NOIDENTD);
    rp->Patterns = NULL;
    rp->MaxCnx = 0;
    rp->Streaming = true;
    rp->Skip = false;
    rp->Ignore = false;
    rp->ResendId = true;
    rp->List = true;
    rp->RequireTLS = false;
    rp->Xbatch = false;
    rp->HoldTime = 0;
    rp++;
    (*count)++;
#endif /* !defined(HAVE_UNIX_DOMAIN_SOCKETS) */

    linecount = 0;
    infocount = 0;
    groupcount = 0; /* no group defined yet */
    groups = 0;
    peer_params.Label = NULL;
    default_params.Streaming = true;
    default_params.Skip = false;
    default_params.Ignore = false;
    default_params.ResendId = true;
    default_params.List = true;
    default_params.RequireTLS = false;
    default_params.Xbatch = false;
    default_params.MaxCnx = 0;
    default_params.HoldTime = 0;
    default_params.Password = NOPASS;
    default_params.Identd = NOIDENTD;
    default_params.Pattern = NULL;
    peer_params.Keysetbit = 0;

    /* Read the file to add all the hosts. */
    while ((word = RCreaddata(&linecount, F, &toolong)) != NULL) {
        /* group */
        if (!strncmp(word, GROUP, sizeof GROUP)) {
            free(word);
            /* name of the group */
            if ((word = RCreaddata(&linecount, F, &toolong)) == NULL) {
                syslog(L_ERROR, GROUP_NAME, LogName, filename, linecount);
                break;
            }
            RCadddata(data, &infocount, K_BEGIN_GROUP, T_STRING, word);
            groupcount++;
            if (groupcount == 1) {
                /* First group block. */
                group_params = groups = xmalloc(sizeof(REMOTEHOST));
            } else if (groupcount >= maxgroup) {
                /* Alloc 5 groups for extra nested group blocks. */
                groups =
                    xrealloc(groups, (groupcount + 4) * sizeof(REMOTEHOST));
                maxgroup += 5;
                group_params = groups + groupcount - 1;
            } else {
                /* Nested group block (no need to extend groups). */
                group_params++;
            }
            group_params->Label = word;
            group_params->Skip = groupcount > 1 ? groups[groupcount - 2].Skip
                                                : default_params.Skip;
            group_params->Ignore = groupcount > 1
                                       ? groups[groupcount - 2].Ignore
                                       : default_params.Ignore;
            group_params->Streaming = groupcount > 1
                                          ? groups[groupcount - 2].Streaming
                                          : default_params.Streaming;
            group_params->ResendId = groupcount > 1
                                         ? groups[groupcount - 2].ResendId
                                         : default_params.ResendId;
            group_params->List = groupcount > 1 ? groups[groupcount - 2].List
                                                : default_params.List;
            group_params->RequireTLS = groupcount > 1
                                           ? groups[groupcount - 2].RequireTLS
                                           : default_params.RequireTLS;
            group_params->Xbatch = groupcount > 1
                                       ? groups[groupcount - 2].Xbatch
                                       : default_params.Xbatch;
            group_params->Pattern = groupcount > 1
                                        ? groups[groupcount - 2].Pattern
                                        : default_params.Pattern;
            group_params->Password = groupcount > 1
                                         ? groups[groupcount - 2].Password
                                         : default_params.Password;
            group_params->Identd = groupcount > 1
                                       ? groups[groupcount - 2].Identd
                                       : default_params.Identd;
            group_params->MaxCnx = groupcount > 1
                                       ? groups[groupcount - 2].MaxCnx
                                       : default_params.MaxCnx;
            group_params->HoldTime = groupcount > 1
                                         ? groups[groupcount - 2].HoldTime
                                         : default_params.HoldTime;

            if ((word = RCreaddata(&linecount, F, &toolong)) == NULL) {
                syslog(L_ERROR, LEFT_BRACE, LogName, filename, linecount);
                break;
            }
            /* left brace */
            if (strncmp(word, "{", 1)) {
                free(word);
                syslog(L_ERROR, LEFT_BRACE, LogName, filename, linecount);
                break;
            } else
                free(word);
            peer_params.Keysetbit = 0;
            continue;
        }

        /* peer */
        if (!strncmp(word, PEER, sizeof PEER)) {
            free(word);
            if (peer_params.Label != NULL) {
                /* peer can't contain peer */
                syslog(L_ERROR, PEER_IN_PEER, LogName, filename, linecount);
                break;
            }
            if ((word = RCreaddata(&linecount, F, &toolong)) == NULL) {
                syslog(L_ERROR, PEER_NAME, LogName, filename, linecount);
                break;
            }
            RCadddata(data, &infocount, K_BEGIN_PEER, T_STRING, word);
            /* name of the peer */
            peer_params.Label = word;
            peer_params.Name = NULL;
            peer_params.Skip =
                groupcount > 0 ? group_params->Skip : default_params.Skip;
            peer_params.Ignore =
                groupcount > 0 ? group_params->Ignore : default_params.Ignore;
            peer_params.Streaming = groupcount > 0 ? group_params->Streaming
                                                   : default_params.Streaming;
            peer_params.ResendId = groupcount > 0 ? group_params->ResendId
                                                  : default_params.ResendId;
            peer_params.List =
                groupcount > 0 ? group_params->List : default_params.List;
            peer_params.RequireTLS = groupcount > 0
                                         ? group_params->RequireTLS
                                         : default_params.RequireTLS;
            peer_params.Xbatch =
                groupcount > 0 ? group_params->Xbatch : default_params.Xbatch;
            peer_params.Pattern = groupcount > 0 ? group_params->Pattern
                                                 : default_params.Pattern;
            peer_params.Password = groupcount > 0 ? group_params->Password
                                                  : default_params.Password;
            peer_params.Identd =
                groupcount > 0 ? group_params->Identd : default_params.Identd;
            peer_params.MaxCnx =
                groupcount > 0 ? group_params->MaxCnx : default_params.MaxCnx;
            peer_params.HoldTime = groupcount > 0 ? group_params->HoldTime
                                                  : default_params.HoldTime;

            peer_params.Keysetbit = 0;

            if ((word = RCreaddata(&linecount, F, &toolong)) == NULL) {
                syslog(L_ERROR, LEFT_BRACE, LogName, filename, linecount);
                break;
            }
            /* left brace */
            if (strncmp(word, "{", 1)) {
                syslog(L_ERROR, LEFT_BRACE, LogName, filename, linecount);
                free(word);
                break;
            } else
                free(word);
            continue;
        }

        /* right brace */
        if (!strncmp(word, "}", 1)) {
            free(word);
            if (peer_params.Label != NULL) {
                RCadddata(data, &infocount, K_END_PEER, T_STRING, NULL);

                /* Hostname defaults to label if not given */
                if (peer_params.Name == NULL)
                    peer_params.Name = xstrdup(peer_params.Label);

                for (r = q = RCCommaSplit(xstrdup(peer_params.Name));
                     *q != NULL; q++) {
                    const struct addrinfo hints = {.ai_family = PF_UNSPEC,
                                                   .ai_socktype = SOCK_STREAM};
                    struct addrinfo *res, *res0;
                    int gai_ret;

                    (*count)++;

                    /* Grow the array */
                    j = rp - *list;
                    *list = xrealloc(*list, *count * sizeof(REMOTEHOST));
                    rp = *list + j;

                    if ((gai_ret = getaddrinfo(*q, NULL, &hints, &res0))
                        != 0) {
                        syslog(L_ERROR, "%s cant getaddrinfo %s %s", LogName,
                               *q, gai_strerror(gai_ret));
                        /* decrement *count, since we never got to add this
                         * record. */
                        (*count)--;
                        continue;
                    }
                    /* Count the addresses and see if we have to grow the list
                     */
                    i = 0;
                    for (res = res0; res != NULL; res = res->ai_next)
                        i++;
                    /* Grow the array */
                    j = rp - *list;
                    *count += i - 1;
                    *list = xrealloc(*list, *count * sizeof(REMOTEHOST));
                    rp = *list + j;

                    /* Add all hosts */
                    for (res = res0; res != NULL; res = res->ai_next) {
                        (void) memcpy(&rp->Address, res->ai_addr,
                                      res->ai_addrlen);
                        rp->Name = xstrdup(*q);
                        rp->Label = xstrdup(peer_params.Label);
                        rp->Streaming = peer_params.Streaming;
                        rp->Skip = peer_params.Skip;
                        rp->Ignore = peer_params.Ignore;
                        rp->ResendId = peer_params.ResendId;
                        rp->List = peer_params.List;
                        rp->RequireTLS = peer_params.RequireTLS;
                        rp->Xbatch = peer_params.Xbatch;
                        rp->Password = xstrdup(peer_params.Password);
                        rp->Identd = xstrdup(peer_params.Identd);
                        rp->Patterns =
                            peer_params.Pattern != NULL
                                ? RCCommaSplit(xstrdup(peer_params.Pattern))
                                : NULL;
                        rp->MaxCnx = peer_params.MaxCnx;
                        rp->HoldTime = peer_params.HoldTime;
                        rp++;
                    }
                    freeaddrinfo(res0);
                }
                free(r[0]);
                free(r);
                peer_params.Label = NULL;
                /* Keys set inside the peer must not count as duplicates of
                   keys that follow it at the group level. */
                peer_params.Keysetbit = 0;
            } else if (groupcount > 0 && group_params->Label != NULL) {
                RCadddata(data, &infocount, K_END_GROUP, T_STRING, NULL);
                group_params->Label = NULL;
                groupcount--;
                if (groupcount == 0) {
                    /* We are now outside a group block. */
                    free(groups);
                    maxgroup = 0;
                } else {
                    group_params--;
                }
            } else {
                syslog(L_ERROR, RIGHT_BRACE, LogName, linecount, filename);
            }
            continue;
        }

        /* streaming */
        if (!strncmp(word, STREAMING, sizeof STREAMING)) {
            free(word);
            TEST_CONFIG(K_STREAM, bit);
            if (bit) {
                syslog(L_ERROR, DUPLICATE_KEY, LogName, filename, linecount);
                break;
            }
            if ((word = RCreaddata(&linecount, F, &toolong)) == NULL) {
                break;
            }
            if (strcasecmp(word, "true") == 0 || strcasecmp(word, "yes") == 0
                || strcasecmp(word, "on") == 0)
                flag = true;
            else if (strcasecmp(word, "false") == 0
                     || strcasecmp(word, "no") == 0
                     || strcasecmp(word, "off") == 0)
                flag = false;
            else {
                syslog(L_ERROR, MUST_BE_BOOL, LogName, filename, linecount);
                break;
            }
            RCadddata(data, &infocount, K_STREAM, T_STRING, word);
            if (peer_params.Label != NULL)
                peer_params.Streaming = flag;
            else if (groupcount > 0 && group_params->Label != NULL)
                group_params->Streaming = flag;
            else
                default_params.Streaming = flag;
            SET_CONFIG(K_STREAM);
            continue;
        }

        /* skip */
        if (!strncmp(word, SKIP, sizeof SKIP)) {
            free(word);
            TEST_CONFIG(K_SKIP, bit);
            if (bit) {
                syslog(L_ERROR, DUPLICATE_KEY, LogName, filename, linecount);
                break;
            }
            if ((word = RCreaddata(&linecount, F, &toolong)) == NULL) {
                break;
            }
            if (strcasecmp(word, "true") == 0 || strcasecmp(word, "yes") == 0
                || strcasecmp(word, "on") == 0)
                flag = true;
            else if (strcasecmp(word, "false") == 0
                     || strcasecmp(word, "no") == 0
                     || strcasecmp(word, "off") == 0)
                flag = false;
            else {
                syslog(L_ERROR, MUST_BE_BOOL, LogName, filename, linecount);
                break;
            }
            RCadddata(data, &infocount, K_SKIP, T_STRING, word);
            if (peer_params.Label != NULL)
                peer_params.Skip = flag;
            else if (groupcount > 0 && group_params->Label != NULL)
                group_params->Skip = flag;
            else
                default_params.Skip = flag;
            SET_CONFIG(K_SKIP);
            continue;
        }

        /* ignore */
        if (!strncmp(word, IGNORE, sizeof IGNORE)) {
            free(word);
            TEST_CONFIG(K_IGNORE, bit);
            if (bit) {
                syslog(L_ERROR, DUPLICATE_KEY, LogName, filename, linecount);
                break;
            }
            if ((word = RCreaddata(&linecount, F, &toolong)) == NULL) {
                break;
            }
            if (strcasecmp(word, "true") == 0 || strcasecmp(word, "yes") == 0
                || strcasecmp(word, "on") == 0)
                flag = true;
            else if (strcasecmp(word, "false") == 0
                     || strcasecmp(word, "no") == 0
                     || strcasecmp(word, "off") == 0)
                flag = false;
            else {
                syslog(L_ERROR, MUST_BE_BOOL, LogName, filename, linecount);
                break;
            }
            RCadddata(data, &infocount, K_IGNORE, T_STRING, word);
            if (peer_params.Label != NULL)
                peer_params.Ignore = flag;
            else if (groupcount > 0 && group_params->Label != NULL)
                group_params->Ignore = flag;
            else
                default_params.Ignore = flag;
            SET_CONFIG(K_IGNORE);
            continue;
        }

        /* resendid */
        if (!strncmp(word, RESENDID, sizeof RESENDID)) {
            free(word);
            TEST_CONFIG(K_RESENDID, bit);
            if (bit) {
                syslog(L_ERROR, DUPLICATE_KEY, LogName, filename, linecount);
                break;
            }
            if ((word = RCreaddata(&linecount, F, &toolong)) == NULL) {
                break;
            }
            if (strcasecmp(word, "true") == 0 || strcasecmp(word, "yes") == 0
                || strcasecmp(word, "on") == 0)
                flag = true;
            else if (strcasecmp(word, "false") == 0
                     || strcasecmp(word, "no") == 0
                     || strcasecmp(word, "off") == 0)
                flag = false;
            else {
                syslog(L_ERROR, MUST_BE_BOOL, LogName, filename, linecount);
                break;
            }
            RCadddata(data, &infocount, K_RESENDID, T_STRING, word);
            if (peer_params.Label != NULL)
                peer_params.ResendId = flag;
            else if (groupcount > 0 && group_params->Label != NULL)
                group_params->ResendId = flag;
            else
                default_params.ResendId = flag;
            SET_CONFIG(K_RESENDID);
            continue;
        }

        /* list */
        if (!strncmp(word, LIST, sizeof LIST)) {
            free(word);
            TEST_CONFIG(K_LIST, bit);
            if (bit) {
                syslog(L_ERROR, DUPLICATE_KEY, LogName, filename, linecount);
                break;
            }
            if ((word = RCreaddata(&linecount, F, &toolong)) == NULL) {
                break;
            }
            if (strcasecmp(word, "true") == 0 || strcasecmp(word, "yes") == 0
                || strcasecmp(word, "on") == 0)
                flag = true;
            else if (strcasecmp(word, "false") == 0
                     || strcasecmp(word, "no") == 0
                     || strcasecmp(word, "off") == 0)
                flag = false;
            else {
                syslog(L_ERROR, MUST_BE_BOOL, LogName, filename, linecount);
                break;
            }
            RCadddata(data, &infocount, K_LIST, T_STRING, word);
            if (peer_params.Label != NULL)
                peer_params.List = flag;
            else if (groupcount > 0 && group_params->Label != NULL)
                group_params->List = flag;
            else
                default_params.List = flag;
            SET_CONFIG(K_LIST);
            continue;
        }

        if (strcmp(word, XBATCH) == 0 || strcmp(word, REQ_TLS) == 0) {
            _Keywords key = strcmp(word, XBATCH) == 0 ? K_XBATCH : K_TLS;
            REMOTEHOST *target;

            free(word);
            TEST_CONFIG(key, bit);
            if (bit) {
                syslog(L_ERROR, DUPLICATE_KEY, LogName, filename, linecount);
                break;
            }
            if ((word = RCreaddata(&linecount, F, &toolong)) == NULL) {
                break;
            }
            if (strcasecmp(word, "true") == 0 || strcasecmp(word, "yes") == 0
                || strcasecmp(word, "on") == 0)
                flag = true;
            else if (strcasecmp(word, "false") == 0
                     || strcasecmp(word, "no") == 0
                     || strcasecmp(word, "off") == 0)
                flag = false;
            else {
                syslog(L_ERROR, MUST_BE_BOOL, LogName, filename, linecount);
                break;
            }
            RCadddata(data, &infocount, key, T_STRING, word);
            if (peer_params.Label != NULL)
                target = &peer_params;
            else if (groupcount > 0 && group_params->Label != NULL)
                target = group_params;
            else
                target = &default_params;
            if (key == K_TLS)
                target->RequireTLS = flag;
            else
                target->Xbatch = flag;
            SET_CONFIG(key);
            continue;
        }

        /* max-connections */
        if (!strncmp(word, MAX_CONN, sizeof MAX_CONN)) {
            int max;
            free(word);
            TEST_CONFIG(K_MAX_CONN, bit);
            if (bit) {
                syslog(L_ERROR, DUPLICATE_KEY, LogName, filename, linecount);
                break;
            }
            if ((word = RCreaddata(&linecount, F, &toolong)) == NULL) {
                break;
            }
            RCadddata(data, &infocount, K_MAX_CONN, T_STRING, word);
            for (p = word; isdigit((unsigned char) *p) && *p != '\0'; p++)
                ;
            if (!strcmp(word, "none") || !strcmp(word, "unlimited")) {
                max = 0;
            } else {
                if (*p != '\0') {
                    syslog(L_ERROR, MUST_BE_INT, LogName, filename, linecount);
                    break;
                }
                max = atoi(word);
            }
            if (peer_params.Label != NULL)
                peer_params.MaxCnx = max;
            else if (groupcount > 0 && group_params->Label != NULL)
                group_params->MaxCnx = max;
            else
                default_params.MaxCnx = max;
            SET_CONFIG(K_MAX_CONN);
            continue;
        }

        /* hold-time */
        if (!strncmp(word, HOLD_TIME, sizeof HOLD_TIME)) {
            free(word);
            TEST_CONFIG(K_HOLD_TIME, bit);
            if (bit) {
                syslog(L_ERROR, DUPLICATE_KEY, LogName, filename, linecount);
                break;
            }
            if ((word = RCreaddata(&linecount, F, &toolong)) == NULL) {
                break;
            }
            RCadddata(data, &infocount, K_HOLD_TIME, T_STRING, word);
            for (p = word; isdigit((unsigned char) *p) && *p != '\0'; p++)
                ;
            if (*p != '\0') {
                syslog(L_ERROR, MUST_BE_INT, LogName, filename, linecount);
                break;
            }
            if (peer_params.Label != NULL)
                peer_params.HoldTime = atoi(word);
            else if (groupcount > 0 && group_params->Label != NULL)
                group_params->HoldTime = atoi(word);
            else
                default_params.HoldTime = atoi(word);
            SET_CONFIG(K_HOLD_TIME);
            continue;
        }

        /* hostname */
        if (!strncmp(word, HOSTNAME, sizeof HOSTNAME)) {
            free(word);
            TEST_CONFIG(K_HOSTNAME, bit);
            if (bit) {
                syslog(L_ERROR, DUPLICATE_KEY, LogName, filename, linecount);
                break;
            }
            if ((word = RCreaddata(&linecount, F, &toolong)) == NULL) {
                break;
            }
            RCadddata(data, &infocount, K_HOSTNAME, T_STRING, word);
            peer_params.Name = word;
            SET_CONFIG(K_HOSTNAME);
            continue;
        }

        /* password */
        if (!strncmp(word, PASSWORD, sizeof PASSWORD)) {
            free(word);
            TEST_CONFIG(K_PASSWORD, bit);
            if (bit) {
                syslog(L_ERROR, DUPLICATE_KEY, LogName, filename, linecount);
                break;
            }
            if ((word = RCreaddata(&linecount, F, &toolong)) == NULL) {
                break;
            }
            RCadddata(data, &infocount, K_PASSWORD, T_STRING, word);
            if (peer_params.Label != NULL)
                peer_params.Password = word;
            else if (groupcount > 0 && group_params->Label != NULL)
                group_params->Password = word;
            else
                default_params.Password = word;
            SET_CONFIG(K_PASSWORD);
            continue;
        }

        /* identd */
        if (!strncmp(word, IDENTD, sizeof IDENTD)) {
            free(word);
            TEST_CONFIG(K_IDENTD, bit);
            if (bit) {
                syslog(L_ERROR, DUPLICATE_KEY, LogName, filename, linecount);
                break;
            }
            if ((word = RCreaddata(&linecount, F, &toolong)) == NULL) {
                break;
            }
            RCadddata(data, &infocount, K_IDENTD, T_STRING, word);
            if (peer_params.Label != NULL)
                peer_params.Identd = word;
            else if (groupcount > 0 && group_params->Label != NULL)
                group_params->Identd = word;
            else
                default_params.Identd = word;
            SET_CONFIG(K_IDENTD);
            continue;
        }

        /* patterns */
        if (!strncmp(word, PATTERNS, sizeof PATTERNS)) {
            TEST_CONFIG(K_PATTERNS, bit);
            if (bit) {
                syslog(L_ERROR, DUPLICATE_KEY, LogName, filename, linecount);
                break;
            }
            free(word);
            if ((word = RCreaddata(&linecount, F, &toolong)) == NULL) {
                break;
            }
            RCadddata(data, &infocount, K_PATTERNS, T_STRING, word);
            if (peer_params.Label != NULL)
                peer_params.Pattern = word;
            else if (groupcount > 0 && group_params->Label != NULL)
                group_params->Pattern = word;
            else
                default_params.Pattern = word;
            SET_CONFIG(K_PATTERNS);
            continue;
        }

        if (toolong)
            syslog(L_ERROR, "%s line too long at %d: %s", LogName, --linecount,
                   filename);
        else
            syslog(L_ERROR, "%s Unknown value line %d: %s", LogName, linecount,
                   filename);
        free(word);
        break;
    }
    RCadddata(data, &infocount, K_END, T_STRING, NULL);

    if (feof(F)) {
        if (peer_params.Label != NULL)
            syslog(L_ERROR, INCOMPLETE_PEER, LogName, peer_params.Label,
                   filename, linecount);
        if (groupcount > 0 && group_params->Label != NULL)
            syslog(L_ERROR, INCOMPLETE_GROUP, LogName, group_params->Label,
                   filename, linecount);
    } else
        syslog(L_ERROR, "%s Syntax error in %s at or before line %d", LogName,
               filename, linecount);

    if (Fclose(F) == EOF)
        syslog(L_ERROR, "%s cant fclose %s %m", LogName, filename);
}


/*
**  Indent a line with 3 * c blanks.
**  Used by RCwritelist().
*/
static void
RCwritelistindent(FILE *F, int c)
{
    int i;

    for (i = 0; i < c; i++)
        fprintf(F, "   ");
}

/*
**  Add double quotes around a string, if needed.
**  Used by RCwritelist().
*/
static void
RCwritelistvalue(FILE *F, char *value)
{
    if (*value == '\0' || strchr(value, '\n') || strchr(value, ' ')
        || strchr(value, '\t'))
        fprintf(F, "\"%s\"", value);
    else
        fprintf(F, "%s", value);
}

/*
**  Write the incoming configuration (memory->disk).
*/
static void UNUSED
RCwritelist(char *filename)
{
    FILE *F;
    int i;
    int inc;
    char *p;
    char *q;
    char *r;

    if ((F = Fopen(filename, "w", TEMPORARYOPEN)) == NULL) {
        syslog(L_FATAL, "%s cant write %s: %m", LogName, filename);
        return;
    }

    /* Write a standard header. */

    /* Find the filename */
    p = concatpath(innconf->pathetc, INN_PATH_INNDHOSTS);
    for (r = q = p; *p; p++)
        if (*p == '/')
            q = p + 1;

    fprintf(F, "##  %s -- Configuration of incoming news feeds\n", q);
    free(r);
    fprintf(F, "##\n\n");

    /* ... */

    inc = 0;
    for (i = 0; RCpeerlistfile[i].key != K_END; i++) {
        switch (RCpeerlistfile[i].key) {
        case K_BEGIN_PEER:
            fputc('\n', F);
            RCwritelistindent(F, inc);
            fprintf(F, "%s %s {\n", PEER, RCpeerlistfile[i].value);
            inc++;
            break;
        case K_BEGIN_GROUP:
            fputc('\n', F);
            RCwritelistindent(F, inc);
            fprintf(F, "%s %s {\n", GROUP, RCpeerlistfile[i].value);
            inc++;
            break;
        case K_END_PEER:
        case K_END_GROUP:
            inc--;
            RCwritelistindent(F, inc);
            fprintf(F, "}\n");
            break;
        case K_STREAM:
            RCwritelistindent(F, inc);
            fprintf(F, "%s\t", STREAMING);
            RCwritelistvalue(F, RCpeerlistfile[i].value);
            fputc('\n', F);
            break;
        case K_SKIP:
            RCwritelistindent(F, inc);
            fprintf(F, "%s\t", SKIP);
            RCwritelistvalue(F, RCpeerlistfile[i].value);
            fputc('\n', F);
            break;
        case K_IGNORE:
            RCwritelistindent(F, inc);
            fprintf(F, "%s\t", IGNORE);
            RCwritelistvalue(F, RCpeerlistfile[i].value);
            fputc('\n', F);
            break;
        case K_RESENDID:
            RCwritelistindent(F, inc);
            fprintf(F, "%s\t", RESENDID);
            RCwritelistvalue(F, RCpeerlistfile[i].value);
            fputc('\n', F);
            break;
        case K_LIST:
            RCwritelistindent(F, inc);
            fprintf(F, "%s\t", LIST);
            RCwritelistvalue(F, RCpeerlistfile[i].value);
            fputc('\n', F);
            break;
        case K_TLS:
            RCwritelistindent(F, inc);
            fprintf(F, "%s\t", REQ_TLS);
            RCwritelistvalue(F, RCpeerlistfile[i].value);
            fputc('\n', F);
            break;
        case K_XBATCH:
            RCwritelistindent(F, inc);
            fprintf(F, "%s\t", XBATCH);
            RCwritelistvalue(F, RCpeerlistfile[i].value);
            fputc('\n', F);
            break;
        case K_HOSTNAME:
            RCwritelistindent(F, inc);
            fprintf(F, "%s\t", HOSTNAME);
            RCwritelistvalue(F, RCpeerlistfile[i].value);
            fputc('\n', F);
            break;
        case K_MAX_CONN:
            RCwritelistindent(F, inc);
            fprintf(F, "%s\t", MAX_CONN);
            RCwritelistvalue(F, RCpeerlistfile[i].value);
            fputc('\n', F);
            break;
        case K_HOLD_TIME:
            RCwritelistindent(F, inc);
            fprintf(F, "%s\t", HOLD_TIME);
            RCwritelistvalue(F, RCpeerlistfile[i].value);
            fputc('\n', F);
            break;
        case K_PASSWORD:
            RCwritelistindent(F, inc);
            fprintf(F, "%s\t", PASSWORD);
            RCwritelistvalue(F, RCpeerlistfile[i].value);
            fputc('\n', F);
            break;
        case K_IDENTD:
            RCwritelistindent(F, inc);
            fprintf(F, "%s\t", IDENTD);
            RCwritelistvalue(F, RCpeerlistfile[i].value);
            fputc('\n', F);
            break;
        case K_PATTERNS:
            RCwritelistindent(F, inc);
            fprintf(F, "%s\t", PATTERNS);
            RCwritelistvalue(F, RCpeerlistfile[i].value);
            fputc('\n', F);
            break;
        default:
            fprintf(F, "##  ***ERROR***\n");
        }
    }
    if (Fclose(F) == EOF)
        syslog(L_ERROR, "%s cant fclose %s %m", LogName, filename);
}

void
RCreadlist(void)
{
    static char *INNDHOSTS = NULL;

    if (INNDHOSTS == NULL)
        INNDHOSTS = concatpath(innconf->pathetc, INN_PATH_INNDHOSTS);
    StreamingOff = false;
    RCreadfile(&RCpeerlistfile, &RCpeerlist, &RCnpeerlist, INNDHOSTS);
    /* RCwritelist("/tmp/incoming.conf.new"); */
}

/*
**  Find the name of a remote host we've connected to.
**  Note that when cp->Address.ss_family is 0, the connection is local
**  and the caller should use "localhost".
*/
char *
RChostname(const CHANNEL *cp)
{
    static char buff[INET6_ADDRSTRLEN];
    REMOTEHOST *rp;
    int i;

    for (rp = RCpeerlist, i = RCnpeerlist; --i >= 0; rp++)
        if (network_sockaddr_equal((struct sockaddr *) &cp->Address,
                                   (struct sockaddr *) &rp->Address))
            return rp->Name;
    network_sockaddr_sprint(buff, sizeof(buff),
                            (struct sockaddr *) &cp->Address);
    return buff;
}

/*
**  Is the remote site allowed to post to this group?
*/
int
RCcanpost(CHANNEL *cp, char *group)
{
    REMOTEHOST *rp;
    char match;
    char subvalue;
    char **argv;
    char *pat;
    int i;

    /* Connections from lc.c are from local nnrpd and should always work */
    if (cp->Address.ss_family == 0)
        return 1;

    for (rp = RCpeerlist, i = RCnpeerlist; --i >= 0; rp++) {
        if (!network_sockaddr_equal((struct sockaddr *) &cp->Address,
                                    (struct sockaddr *) &rp->Address))
            continue;
        if (rp->Patterns == NULL)
            break;
        for (match = 0, argv = rp->Patterns; (pat = *argv++) != NULL;) {
            subvalue = (*pat != SUB_NEGATE) && (*pat != SUB_POISON) ? 0 : *pat;
            if (subvalue)
                pat++;
            if ((match != subvalue) && uwildmat(group, pat)) {
                if (subvalue == SUB_POISON)
                    return -1;
                match = subvalue;
            }
        }
        return !match;
    }
    return 1;
}


static void RClisten(unsigned int);

/*
**  Create the listening channels.  When IPv6 is available, if only one of
**  bindaddress and bindaddress6 are set, INN only listens on that address.
**  If both are set, INN listens to both IPv4 and IPv6 connections on those
**  addresses.  If neither is set, use getaddrinfo to walk through all the
**  possible addresses.  (When IPv6 isn't available, this is obviously a lot
**  simpler.)
*/
void
RCsetup(void)
{
    CHANNEL *rc;
    unsigned int count, i, start;
    const char *s;

    if (innconf->feedtlsport != 0) {
#ifdef HAVE_FEED_TLS
        if (innconf->feedtlsport > 65535
            || innconf->feedtlsport == innconf->port)
            die("feedtlsport must be a distinct TCP port");
        feed_tls_server();
#else
        die("feedtlsport requires libevent and OpenSSL");
#endif
    }

    /* If systemd socket activation is used, backup its environment variables,
       which are unset by sd_listen_fds(), to be able to restore them later in
       CCxexec() before starting a new innd process. */
    s = getenv(INN_ENV_LISTEN_FDS);
    if (s != NULL) {
        if (setenv(INN_ENV_LISTEN_FDS_BACKUP, s, true) != 0)
            die("setenv failed for INN_BACKUP_LISTEN_FDS");
    }
    s = getenv(INN_ENV_LISTEN_PID);
    if (s != NULL) {
        if (setenv(INN_ENV_LISTEN_PID_BACKUP, s, true) != 0)
            die("setenv failed for INN_BACKUP_LISTEN_PID");
    }

    /* Ignore any configured ports if socket activation is being used. */
    count = sd_listen_fds(true);
    if (count > 0) {
        char *p;

        xasprintf(&p, "%u", count);
        if (setenv(INN_ENV_LISTEN_FDS_COUNT, p, true) != 0)
            die("setenv failed for INN_SD_LISTEN_FDS_COUNT");

        free(p);

        /* Make sure that the RCchan array is of the appropriate size. */
        if (chanlimit == 0) {
            chanlimit = count;
            RCchan = xmalloc(chanlimit * sizeof(CHANNEL *));
            start = 0;
        } else {
            for (start = 0; start < chanlimit; start++) {
                if (RCchan[start] == NULL)
                    break;
                if (chanlimit - start < count) {
                    chanlimit += count - (chanlimit - start);
                    RCchan = xrealloc(RCchan, chanlimit * sizeof(CHANNEL *));
                }
            }
        }

        for (i = SD_LISTEN_FDS_START; i < SD_LISTEN_FDS_START + count; i++) {
            if (sd_is_socket(i, AF_UNSPEC, SOCK_STREAM, 1) <= 0)
                die("SERVER can't use socket-activated non-AF_INET socket %u",
                    i);
            if (CHANfromdescriptor(i) == NULL)
                die("SERVER can't use socket-activated non-AF_INET socket: "
                    "file descriptor %u outside channel table",
                    i);
            rc = CHANcreate(i, CTremconn, CSwaiting, RCreader, RCwritedone);
            notice("%s rcsetup %s", LogName, CHANname(rc));
            RCHANadd(rc);
            RCchan[start + i - SD_LISTEN_FDS_START] = rc;
        }

        /* Get the list of hosts we handle. */
        RCreadlist();

        return;
    }

    RClisten(innconf->port);
    if (innconf->feedtlsport != 0)
        RClisten(innconf->feedtlsport);
    RCreadlist();
}


static void
RClisten(unsigned int port)
{
    CHANNEL *rc;
    unsigned int count, i, start;
    int *fds;
    bool okay;

    /* If neither bindaddress or bindaddress6 are set, we have to do this the
       hard way.  Either way, allocate an fds array to hold the file
       descriptors.  Two is probably always sufficient, but we can't tell for
       sure how many will be returned by getaddrinfo and this only happens on
       startup so doing a bit of memory allocation won't hurt. */
    if (innconf->bindaddress == NULL && innconf->bindaddress6 == NULL) {
        network_innbind_all(SOCK_STREAM, port, &fds, &count);
    } else {
        if (innconf->bindaddress != NULL && innconf->bindaddress6 != NULL)
            count = 2;
        else
            count = 1;
        fds = xmalloc(count * sizeof(int));
        i = 0;
        if (innconf->bindaddress6 != NULL) {
            fds[i++] =
                network_innbind_ipv6(SOCK_STREAM, innconf->bindaddress6, port);
        }
        if (innconf->bindaddress != NULL) {
            fds[i] =
                network_innbind_ipv4(SOCK_STREAM, innconf->bindaddress, port);
        }
    }

    /* Append the new listeners.  A failed bind can leave a hole in the
       first set that must not overwrite a later, working socket. */
    start = chanlimit;
    chanlimit += count;
    RCchan = xrealloc(RCchan, chanlimit * sizeof(*RCchan));
    memset(RCchan + start, 0, count * sizeof(*RCchan));

    /* Walk the list of file descriptors, listen on each, and create new
       channels for each.  Some IPv6 systems already listening on the IPv6
       wildcard address will return EADDRINUSE when trying to listen to the
       IPv4 socket; just ignore that error. */
    okay = false;
    for (i = 0; i < count; i++) {
        if (fds[i] < 0)
            continue;
        if (CHANfromdescriptor(fds[i]) == NULL) {
            warn("SERVER cant listen to socket: file descriptor %d outside "
                 "channel table",
                 fds[i]);
            close(fds[i]);
            continue;
        }
        if (network_nntp_listen(fds[i], innconf->maxlisten) < 0) {
            if (i == 0 || errno != EADDRINUSE)
                syswarn("SERVER cant listen to socket");
            close(fds[i]);
            continue;
        }
        rc = CHANcreate(fds[i], CTremconn, CSwaiting, RCreader, RCwritedone);
        notice("%s rcsetup %s", LogName, CHANname(rc));
        RCHANadd(rc);
        RCchan[start + i] = rc;
        okay = true;
    }

    /* Bail if we couldn't listen on any sockets. */
    if (!okay)
        die("SERVER cant listen on any sockets");

    free(fds);
}


/*
**  Cleanly shut down the channel.
*/
void
RCclose(void)
{
    REMOTEHOST *rp;
    int i;
    unsigned int j;

    for (j = 0; j < chanlimit; j++) {
        if (RCchan[j] != NULL) {
            /* Do not close the listening sockets if socket activation is being
               used because they need to be passed as-is by CCxexec() to the
               next innd process. */
            if (CHANsystemdsa(RCchan[j]))
                continue;
            CHANclose(RCchan[j], CHANname(RCchan[j]));
        }
    }
    if (chanlimit != 0)
        free(RCchan);
    RCchan = NULL;
    chanlimit = 0;
    if (RCpeerlist) {
        for (rp = RCpeerlist, i = RCnpeerlist; --i >= 0; rp++) {
            free(rp->Name);
            free(rp->Label);
            free(rp->Password);
            free(rp->Identd);
            if (rp->Patterns) {
                free(rp->Patterns[0]);
                free(rp->Patterns);
            }
        }
        free(RCpeerlist);
        RCpeerlist = NULL;
        RCnpeerlist = 0;
    }

    if (RCpeerlistfile) {
        for (i = 0; RCpeerlistfile[i].key != K_END; i++)
            if (RCpeerlistfile[i].value != NULL)
                free(RCpeerlistfile[i].value);
        free(RCpeerlistfile);
        RCpeerlistfile = NULL;
    }
}
