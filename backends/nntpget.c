/*
**  Connect to a remote site, and get news from it to offer to our local
**  server.  Read list on stdin, or get it via NEWNEWS command.  Writes
**  list of articles still needed to stdout.
*/

#include "portable/system.h"

#include "portable/socket.h"
#include <errno.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/uio.h>

#ifdef HAVE_SYS_TIME_H
#    include <sys/time.h>
#endif
#include <time.h>

/* Needed on AIX 4.1 to get fd_set and friends. */
#ifdef HAVE_SYS_SELECT_H
#    include <sys/select.h>
#endif

#include "inn/history.h"
#include "inn/innconf.h"
#include "inn/libinn.h"
#include "inn/messages.h"
#include "inn/nntp.h"
#include "inn/paths.h"

/* Let the test peer listen on an ephemeral port. */
#ifdef TESTING
#    define REMOTE_PORT innconf->port
#else
#    define REMOTE_PORT NNTP_PORT
#endif

/*
**  All information about a site we are connected to.
*/
typedef struct _SITE {
    char *Name;
    int Rfd;
    int Wfd;
    char Buffer[BUFSIZ];
    char *bp;
    int Count;
} SITE;


/*
**  Global variables.
*/
static struct iovec SITEvec[2];
static char SITEv1[] = "\r\n";
static char READER[] = "MODE READER";
static unsigned long STATgot;
static unsigned long STAToffered;
static unsigned long STATsent;
static unsigned long STATrejected;
static struct history *History;


/*
**  Prototypes.
*/
static void Usage(const char *) __attribute__((__noreturn__));


/*
**  Read a line of input, with timeout.  On failure leave errno set for
**  syswarn and sysdie, or clear it on EOF since there is no system error.
*/
static bool
SITEread(SITE *sp, char *start)
{
    char *p;
    char *end;
    struct timeval t;
    fd_set rmask;
    ssize_t count;
    int i;
    char c;

    for (p = start, end = &start[NNTP_MAXLEN_COMMAND - 1];;) {
        if (sp->Count == 0) {
            /* Fill the buffer. */
        Again:
            FD_ZERO(&rmask);
            FD_SET(sp->Rfd, &rmask);
            t.tv_sec = DEFAULT_TIMEOUT;
            t.tv_usec = 0;
            i = select(sp->Rfd + 1, &rmask, NULL, NULL, &t);
            if (i < 0) {
                if (errno == EINTR)
                    goto Again;
                return false;
            }
            if (i == 0 || !FD_ISSET(sp->Rfd, &rmask)) {
                errno = ETIMEDOUT;
                return false;
            }
            count = read(sp->Rfd, sp->Buffer, sizeof sp->Buffer);
            if (count < 0)
                return false;
            if (count == 0) {
                errno = 0;
                return false;
            }
            sp->Count = count;
            sp->bp = sp->Buffer;
        }

        /* Process next character. */
        sp->Count--;
        c = *sp->bp++;
        if (c == '\n')
            break;
        if (p < end)
            *p++ = c;
    }

    /* If last two characters are \r\n, kill the \r as well as the \n. */
    if (p > start && p < end && p[-1] == '\r')
        p--;
    *p = '\0';
    return true;
}


/*
**  Send a line to the server, adding \r\n.  Don't need to do dot-escape
**  since it's only for sending DATA to local site, and the data we got from
**  the remote site already is escaped.
*/
static bool
SITEwrite(SITE *sp, const char *p, int i)
{
    SITEvec[0].iov_base = (char *) p;
    SITEvec[0].iov_len = i;
    return xwritev(sp->Wfd, SITEvec, 2) >= 0;
}


static SITE *
SITEconnect(char *host)
{
    FILE *From;
    FILE *To;
    SITE *sp;
    int i;

    /* Connect and identify ourselves. */
    if (host)
        i = NNTPconnect(host, REMOTE_PORT, &From, &To, NULL, 0);
    else {
        host = innconf->server;
        if (host == NULL)
            die("no server specified and server not set in inn.conf");
        i = NNTPlocalopen(&From, &To, NULL, 0);
        /* SITEread needs a selectable descriptor even on a Unix socket. */
        if (i == 0 && !isvalidfd(fileno(From))) {
            fclose(From);
            fclose(To);
            errno = EMFILE;
            return NULL;
        }
    }
    /* Let the caller report the failure; NNTPlocalopen does not use host. */
    if (i < 0)
        return NULL;

    if (NNTPsendpassword(host, From, To) < 0)
        sysdie("cannot authenticate to %s", host);

    /* Build the structure. */
    sp = xmalloc(sizeof(SITE));
    sp->Name = host;
    sp->Rfd = fileno(From);
    sp->Wfd = fileno(To);
    sp->bp = sp->Buffer;
    sp->Count = 0;
    return sp;
}


/*
**  Send "quit" to a site, and get its reply.
*/
static void
SITEquit(SITE *sp)
{
    char buff[NNTP_MAXLEN_COMMAND];

    if (SITEwrite(sp, "QUIT", 4))
        SITEread(sp, buff);
}


/* Drop an unfinished exchange without sending another command. */
static void
SITEclose(SITE *sp)
{
    close(sp->Wfd);
    if (sp->Rfd != sp->Wfd)
        close(sp->Rfd);
}


/* Save the time before NEWNEWS so the next run includes articles that
   arrive during the transfer (RFC 3977 7.5). */
static time_t
checkpoint_time(SITE *remote)
{
    char buff[NNTP_MAXLEN_COMMAND];
    char date[9], hour[7];
    const char *stamp;
    time_t when = (time_t) -1;
    int code;

    if (!SITEwrite(remote, "DATE", 4) || !SITEread(remote, buff))
        sysdie("cannot query the date from %s", remote->Name);
    code = atoi(buff);
    if (code == NNTP_ERR_COMMAND || code == NNTP_ERR_SYNTAX) {
        /* No DATE.  If our clock is ahead of the source, we can still
           miss articles, but at least we won't skip the transfer time. */
        when = time(NULL);
        if (when == (time_t) -1)
            sysdie("cannot get the local time");
        warn("%s does not support DATE; checkpoint will use local time",
             remote->Name);
        return when;
    }
    if (code != NNTP_INFO_DATE)
        die("cannot query the date from %s: %s", remote->Name, buff);

    /* The first token must be exactly 14 digits (RFC 3977 7.1).  Allow
       trailing text but don't truncate a longer token to a valid date. */
    stamp = buff + 3;
    while (*stamp == ' ')
        stamp++;
    if (strcspn(stamp, " ") == 14) {
        memcpy(date, stamp, 8);
        date[8] = '\0';
        memcpy(hour, stamp + 8, 6);
        hour[6] = '\0';
        when = parsedate_nntp(date, hour, false);
    }
    if (when == (time_t) -1)
        die("malformed DATE response from %s: %s", remote->Name, buff);
    return when;
}


/* Only replace the old checkpoint after writing and timestamping the new
   file, so an error leaves the next NEWNEWS starting at the old time. */
static void
write_checkpoint(const char *path, time_t when)
{
    static const char name[] = ".nntpgetXXXXXX";
    const char *slash;
    size_t dirlen;
    char *tmp;
    int fd;
    FILE *file;
    struct stat st;
    mode_t mode;
    struct timeval tv[2];
    bool failed;

    /* Use a short name in the same directory.  The checkpoint name may
       already be as long as the file system permits. */
    slash = strrchr(path, '/');
    dirlen = (slash == NULL) ? 0 : (size_t) (slash - path) + 1;
    tmp = xmalloc(dirlen + sizeof(name));
    memcpy(tmp, path, dirlen);
    memcpy(tmp + dirlen, name, sizeof(name));
    fd = mkstemp(tmp);
    if (fd < 0)
        sysdie("cannot create a temporary file for %s", path);

    /* Only use the umask default if the previous checkpoint is gone. */
    if (stat(path, &st) == 0)
        mode = st.st_mode & 07777;
    else if (errno == ENOENT)
        mode = (mode_t) (0666 & ~NEWSUMASK);
    else {
        unlink(tmp);
        sysdie("cannot stat %s", path);
    }
    if (fchmod(fd, mode) < 0)
        syswarn("cannot set the mode of %s", tmp);
    file = fdopen(fd, "w");
    if (file == NULL) {
        unlink(tmp);
        sysdie("cannot open the temporary file for %s", path);
    }
    fprintf(file, "got %lu offered %lu sent %lu rejected %lu\n", STATgot,
            STAToffered, STATsent, STATrejected);
    failed = ferror(file);
    if (fclose(file) == EOF || failed) {
        unlink(tmp);
        sysdie("cannot write the checkpoint for %s", path);
    }
    tv[0].tv_sec = tv[1].tv_sec = when;
    tv[0].tv_usec = tv[1].tv_usec = 0;
    if (utimes(tmp, tv) < 0) {
        unlink(tmp);
        sysdie("cannot set the timestamp on %s", path);
    }
    if (rename(tmp, path) < 0) {
        unlink(tmp);
        sysdie("cannot rename %s onto %s", tmp, path);
    }
    free(tmp);
}


static bool
HIShaveit(char *mesgid)
{
    return HIScheck(History, mesgid);
}


static void
Usage(const char *p)
{
    warn("%s", p);
    fprintf(stderr, "Usage: nntpget"
                    " [-ov] [-f file] [-n grps] [-t time] [-u file] host\n");
    exit(1);
}


int
main(int ac, char *av[])
{
    char buff[NNTP_MAXLEN_COMMAND];
    char mesgid[NNTP_MAXLEN_MSGID + 10];
    char tbuff[SMBUF];
    const char *Groups;
    char *Since;
    char *path;
    int i;
    struct tm *gt;
    time_t server_time = (time_t) -1;
    struct stat Sb;
    SITE *Remote;
    SITE *Local = NULL;
    FILE *F;
    bool Offer;
    bool Error;
    bool Verbose = false;
    bool clean = true;
    bool LocalBusy = false;
    bool RemoteBusy = false;
    char *Update;
    char *p;

    /* First thing, set up our identity. */
    message_program_name = "nntpget";

    /* A peer that drops the connection must not kill us with SIGPIPE before
       we flush the retry IDs and leave the checkpoint alone. */
    xsignal(SIGPIPE, SIG_IGN);

    /* Let a file-size limit surface as a write error rather than a signal, so
       the checkpoint's temporary file reaches the cleanup path below. */
#ifdef SIGXFSZ
    xsignal(SIGXFSZ, SIG_IGN);
#endif

    /* Set defaults. */
    Groups = NULL;
    Since = NULL;
    Offer = false;
    Update = NULL;
    if (!innconf_read(NULL))
        exit(1);

    umask(NEWSUMASK);

    /* Parse JCL. */
    while ((i = getopt(ac, av, "f:n:t:ou:v")) != EOF)
        switch (i) {
        default:
            Usage("bad flag");
            /* NOTREACHED */
        case 'u':
            Update = optarg;
            goto fallthrough;
        case 'f':
        fallthrough:
            if (Since)
                Usage("only one of -f, -t, or -u may be given");
            if (stat(optarg, &Sb) < 0)
                sysdie("cannot stat %s", optarg);
            gt = gmtime(&Sb.st_mtime);
            snprintf(tbuff, sizeof(tbuff), "%04d%02d%02d %02d%02d%02d GMT",
                     gt->tm_year + 1900, gt->tm_mon + 1, gt->tm_mday,
                     gt->tm_hour, gt->tm_min, gt->tm_sec);
            Since = tbuff;
            break;
        case 'n':
            Groups = optarg;
            break;
        case 'o':
            /* Open the history file. */
            path = concatpath(innconf->pathhistory, INN_PATH_HISTORY);
            History = HISopen(path, innconf->hismethod, HIS_RDONLY);
            if (!History)
                sysdie("cannot open history");
            free(path);
            Offer = true;
            break;
        case 't':
            if (Since)
                Usage("only one of -f, -t, or -u may be given");
            Since = optarg;
            break;
        case 'v':
            Verbose = true;
            break;
        }
    ac -= optind;
    av += optind;
    if (ac != 1)
        Usage("no host given");

    /* Set up the scatter/gather vectors used by SITEwrite. */
    SITEvec[1].iov_base = SITEv1;
    SITEvec[1].iov_len = strlen(SITEv1);

    /* Connect to the remote server. */
    if ((Remote = SITEconnect(av[0])) == NULL)
        sysdie("cannot connect to %s", av[0]);
    if (!SITEwrite(Remote, READER, (int) strlen(READER))
        || !SITEread(Remote, buff))
        sysdie("cannot start reading");

    if (Since == NULL) {
        F = stdin;
        if (Groups)
            Usage("-n flag not allowed when reading stdin");
    } else {
        char *msgidfile;
        int msgidfd;

        /* Ask the server for a list of what's new. */
        if (Groups == NULL)
            Groups = "*";

        if (Update)
            server_time = checkpoint_time(Remote);

        snprintf(buff, sizeof(buff), "NEWNEWS %s %s", Groups, Since);
        if (!SITEwrite(Remote, buff, (int) strlen(buff))
            || !SITEread(Remote, buff))
            sysdie("cannot start list");
        if (buff[0] != NNTP_CLASS_OK) {
            SITEquit(Remote);
            die("protocol error from %s, got %s", Remote->Name, buff);
        }

        /* Unlink the list immediately so an interrupted transfer leaves
           no file behind.  Use the descriptor returned by mkstemp. */
        msgidfile = concatpath(innconf->pathtmp, "nntpgetXXXXXX");
        msgidfd = mkstemp(msgidfile);
        if (msgidfd < 0)
            sysdie("cannot create a temporary file");
        if (unlink(msgidfile) < 0)
            syswarn("cannot unlink %s", msgidfile);
        free(msgidfile);
        F = fdopen(msgidfd, "w+");
        if (F == NULL)
            sysdie("cannot open the Message-ID list");

        /* Read and store the Message-ID list. */
        for (;;) {
            if (!SITEread(Remote, buff)) {
                syswarn("cannot read from %s", Remote->Name);
                fclose(F);
                exit(1);
            }
            if (strcmp(buff, ".") == 0)
                break;
            if (Offer && HIShaveit(buff))
                continue;
            if (fprintf(F, "%s\n", buff) == EOF || ferror(F)) {
                syswarn("cannot write the Message-ID list");
                fclose(F);
                exit(1);
            }
        }
        if (fflush(F) == EOF) {
            syswarn("cannot flush the Message-ID list");
            fclose(F);
            SITEquit(Remote);
            exit(1);
        }
        if (fseeko(F, 0, SEEK_SET) < 0)
            sysdie("cannot rewind the Message-ID list");
    }

    if (Offer) {
        /* Connect to the local server. */
        if ((Local = SITEconnect((char *) NULL)) == NULL) {
            syswarn("cannot connect to local server");
            fclose(F);
            exit(1);
        }
    }

    /* Loop through the list of Message-ID's. */
    while (fgets(mesgid, sizeof mesgid, F) != NULL) {
        STATgot++;
        if ((p = strchr(mesgid, '\n')) != NULL)
            *p = '\0';

        if (Offer) {
            /* See if the local server wants it. */
            STAToffered++;
            snprintf(buff, sizeof(buff), "IHAVE %s", mesgid);
            if (!SITEwrite(Local, buff, (int) strlen(buff))
                || !SITEread(Local, buff)) {
                /* The server may have received only part of IHAVE or may
                   already be waiting for the article.  Don't send QUIT. */
                LocalBusy = true;
                syswarn("cannot offer %s", mesgid);
                clean = false;
                break;
            }
            i = atoi(buff);
            if (i == NNTP_FAIL_IHAVE_REFUSE)
                /* 435: the local server does not want it; move on. */
                continue;
            if (i != NNTP_CONT_IHAVE) {
                /* Anything but 335 (send it) or 435 (unwanted) is a deferral
                   (436) or an operational failure (for example 403, 480 or
                   502).  Stop and keep the checkpoint so these articles are
                   retried later (RFC 3977 6.3.2). */
                warn("%s to %s", buff, mesgid);
                clean = false;
                break;
            }
            /* The local server accepted the offer (335) and now waits for the
               article; it is left in that state if we break off below. */
            LocalBusy = true;
        }

        /* Try to get the article. */
        snprintf(buff, sizeof(buff), "ARTICLE %s", mesgid);
        if (!SITEwrite(Remote, buff, (int) strlen(buff))
            || !SITEread(Remote, buff)) {
            RemoteBusy = true;
            syswarn("cannot get %s", mesgid);
            clean = false;
            break;
        }
        if (atoi(buff) != NNTP_OK_ARTICLE) {
            if (atoi(buff) != NNTP_FAIL_MSGID_NOTFOUND) {
                /* Not a missing article but a transient or operational
                   failure (for example 403 or 480): stop and keep the
                   checkpoint rather than skip past the article. */
                warn("%s to %s", buff, mesgid);
                clean = false;
                break;
            }
            if (Offer) {
                /* We told the local server to send it but the remote no
                   longer has it; end the offer with an empty article so the
                   local server releases it, then move on. */
                if (!SITEwrite(Local, ".", 1)) {
                    syswarn("cannot abort the offer of %s", mesgid);
                    clean = false;
                    break;
                }
                if (!SITEread(Local, buff)) {
                    syswarn("no reply after %s", mesgid);
                    clean = false;
                    break;
                }
                LocalBusy = false;
                i = atoi(buff);
                if (i != NNTP_FAIL_IHAVE_REJECT && i != NNTP_OK_IHAVE) {
                    /* A deferral or an operational failure (for example 436
                       or 403) while aborting: stop and keep the checkpoint
                       rather than treat the offer as settled. */
                    warn("%s to %s", buff, mesgid);
                    clean = false;
                    break;
                }
            }
            continue;
        }

        /* The ARTICLE reply is incomplete until we read the final dot. */
        RemoteBusy = true;
        if (Verbose) {
            notice("%s", mesgid);
            if (ferror(stdout)) {
                clean = false;
                break;
            }
        }

        /* Read each line in the article and write it. */
        for (Error = false;;) {
            if (!SITEread(Remote, buff)) {
                syswarn("cannot read %s from %s", mesgid, Remote->Name);
                Error = true;
                break;
            }
            if (Offer) {
                if (!SITEwrite(Local, buff, (int) strlen(buff))) {
                    syswarn("cannot send %s", mesgid);
                    Error = true;
                    break;
                }
            } else if (printf("%s\n", buff) < 0) {
                /* Stop at once on a stdout write error (for example a reader
                   that closed the pipe); with SIGPIPE ignored the loop would
                   otherwise fetch and discard the rest of the list. */
                Error = true;
                break;
            }
            if (strcmp(buff, ".") == 0)
                break;
        }
        if (Error) {
            clean = false;
            break;
        }
        RemoteBusy = false;
        STATsent++;

        /* How did the local server respond? */
        if (Offer) {
            if (!SITEread(Local, buff)) {
                syswarn("no reply after %s", mesgid);
                clean = false;
                break;
            }
            LocalBusy = false;
            i = atoi(buff);
            if (i == NNTP_OK_IHAVE)
                /* 235: accepted. */
                continue;
            if (i == NNTP_FAIL_IHAVE_REJECT) {
                /* 437: permanently rejected.  The article is settled. */
                warn("%s to %s", buff, mesgid);
                STATrejected++;
                continue;
            }
            /* A deferral (436) or any other reply (for example 403 or 480):
               stop and keep the checkpoint. */
            warn("%s to %s", buff, mesgid);
            clean = false;
            break;
        }
    }

    /* Close unfinished exchanges before a read from stdin can block.
       The local server could read QUIT as article data, and waiting for
       a reply from the source could block on the rest of the article. */
    if (LocalBusy)
        SITEclose(Local);
    if (RemoteBusy)
        SITEclose(Remote);

    /* A failed offer leaves the current ID in mesgid, including when we
       could not cancel an offer after a 430.  Write it before reading the
       remaining IDs.  Flush before each potentially blocking stdin read so
       a broken output pipe stops us even if the producer stays open. */
    if (Offer && !clean) {
        while (!ferror(stdout)) {
            if (printf("%s\n", mesgid) < 0)
                break;
            if (F == stdin && fflush(stdout) == EOF)
                break;
            if (fgets(mesgid, sizeof mesgid, F) == NULL)
                break;
            if ((p = strchr(mesgid, '\n')) != NULL)
                *p = '\0';
            STATgot++;
        }
    }
    /* Report output failures before closing the input or talking to either
       server can change errno. */
    if (ferror(stdout) || fflush(stdout) == EOF) {
        syswarn("cannot write to stdout");
        clean = false;
    }
    if (ferror(F))
        clean = false;
    fclose(F);

    /* Send QUIT only on connections still in command mode. */
    if (!RemoteBusy)
        SITEquit(Remote);
    if (Offer && !LocalBusy)
        SITEquit(Local);

    if (Update && clean)
        write_checkpoint(Update, server_time);

    exit(clean ? 0 : 1);
    /* NOTREACHED */
}
