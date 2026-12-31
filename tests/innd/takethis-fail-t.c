/*
**  Test article storage, history, overview and Xref failures in innd.
**
**  Articles are sent through a socket pair to the real NNTP channel reader
**  and posted with ARTpost.  A storage failure comes from the storage API
**  being read only, as before SMsetup and SMinit.  A history failure comes
**  from the history text file descriptor being replaced with a read-only one,
**  so the write fails with EBADF.  In both cases, the article is wanted
**  later, so its Message-ID must not be remembered.  IHAVE must answer 436
**  and keep the connection open.  TAKETHIS must answer 400 and close the
**  connection, without processing a second TAKETHIS sent in the same write.
**  The reply and the article log line of a history failure must report the
**  error of the failed write, so syslog is replaced by a function that can
**  change errno, as some systems' syslog does.  This covers the syslog call
**  in ARTpost; the warning of the history library is captured, so its log
**  handlers do not run.  A duplicate sent with TAKETHIS must still be
**  refused with 439, keeping the connection open.  A wall clock step while
**  an article is received must not count toward its transfer time.
*/

/* glibc's fortified syslog.h defines syslog inline, which would conflict with
   the replacement below. */
#undef _FORTIFY_SOURCE

#include "portable/system.h"

#include "portable/socket.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/stat.h>
#ifdef HAVE_SYS_TIME_H
#    include <sys/time.h>
#endif

#include "inn/buffer.h"
#include "inn/fdflag.h"
#include "inn/history.h"
#include "inn/innconf.h"
#include "inn/libinn.h"
#include "inn/messages.h"
#include "inn/ov.h"
#include "inn/storage.h"
#include "tap/basic.h"
#include "tap/messages.h"

#include "../../innd/innd.h"
#include "fakeinnd.h"
#include "innperl.h"

/* Most reads process() makes before it gives up on a channel that stays
   readable. */
#define MAXREADS 1000

#ifndef O_ACCMODE
#    define O_ACCMODE (O_RDONLY | O_WRONLY | O_RDWR)
#endif

static char tmpdir[] = "takethis-fail-XXXXXX";
static char *histpath;
static int fdlimit;

/* Whether syslog changes errno, set while history writes fail and the
   channel closes. */
static bool syslog_changes_errno = false;

/* Supply the overview result to ARTpost except in the xrefslave tests,
   which use tradindexed.  Check the same token before and after rejection
   so a failed store cannot look like a successful cancellation. */
static OVADDRESULT overview_result;
static TOKEN overview_token;
static bool was_stored;

static bool
in_spool(TOKEN token)
{
    ARTHANDLE *article = SMretrieve(token, RETR_STAT);

    if (article == NULL) {
        if (SMerrno != SMERR_NOENT)
            bail("cannot check stored article: %s", SMerrorstr);
        return false;
    }
    SMfreearticle(article);
    return true;
}

OVADDRESULT test_OVadd(TOKEN, char *, int, time_t, time_t);

OVADDRESULT
test_OVadd(TOKEN token, char *data, int len, time_t arrived, time_t expires)
{
    overview_token = token;
    was_stored = in_spool(token);
    if (innconf->xrefslave)
        return OVadd(token, data, len, arrived, expires);
    return overview_result;
}

/* Replace syslog in the innd objects linked into this test, discarding the
   message.  Built with _FORTIFY_SOURCE on glibc, they call __syslog_chk
   instead.  Calls from a shared libinn may still reach the system syslog. */
void
syslog(int priority UNUSED, const char *format UNUSED, ...)
{
    if (syslog_changes_errno)
        errno = EINVAL;
}

#ifdef __GLIBC__
void __syslog_chk(int, int, const char *, ...);

void
__syslog_chk(int priority UNUSED, int flag UNUSED, const char *format UNUSED,
             ...)
{
    if (syslog_changes_errno)
        errno = EINVAL;
}
#endif

/* Remove the private directory, including the time-based CAF paths. */
static void
cleanup(int success UNUSED, int primary)
{
    char command[128];

    if (!primary)
        return;
    if (History != NULL) {
        HISclose(History);
        History = NULL;
    }
    free(histpath);
    snprintf(command, sizeof(command), "/bin/rm -rf '%s'", tmpdir);
    if (system(command) != 0)
        diag("cannot remove %s", tmpdir);
}

/* Write a file with the given contents into the temporary directory. */
static void
write_file(const char *name, const char *contents)
{
    char *path;
    FILE *f;

    path = concatpath(tmpdir, name);
    f = fopen(path, "w");
    if (f == NULL)
        sysbail("cannot create %s", path);
    if (fputs(contents, f) == EOF || fclose(f) != 0)
        sysbail("cannot write %s", path);
    free(path);
}

/* Create an NNTP channel that needs no authentication and allows streaming,
   ready to read commands as after the greeting has been written. */
static CHANNEL *
new_channel(int fds[2])
{
    CHANNEL *cp;

    if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) < 0)
        sysbail("cannot create socket pair");
    if (!fdflag_nonblocking(fds[1], true))
        sysbail("cannot set socket nonblocking");
    cp = NCcreate(fds[0], false, true);
    if (cp == NULL)
        bail("cannot create NNTP channel");
    cp->Streaming = true;
    RCHANadd(cp);
    return cp;
}

/* Close the channel if innd has not closed it, and the peer side. */
static void
end_channel(CHANNEL *cp, int fd)
{
    if (cp->Type != CTfree)
        CHANclose(cp, CHANname(cp));
    close(fd);
}

/* Let the channel read and process everything sent so far.  As in the innd
   main loop, the reader is only called while the channel is in the read
   set, so input left after the channel stops reading stays unprocessed. */
static void
process(CHANNEL *cp)
{
    struct pollfd pfd;
    int reads = 0;

    pfd.fd = cp->fd;
    pfd.events = POLLIN;
    while (cp->Type != CTfree && CHANreading(cp) && poll(&pfd, 1, 0) > 0
           && (pfd.revents & POLLIN)) {
        if (++reads > MAXREADS)
            bail("channel still readable after %d reads", MAXREADS);
        (*cp->Reader)(cp);
    }
}

/* Send data to the channel in a single write and process it. */
static void
send_string(CHANNEL *cp, int fd, const char *data)
{
    size_t length = strlen(data);

    /* Only test_OVadd for this article can establish that it was stored. */
    was_stored = false;
    if (write(fd, data, length) != (ssize_t) length)
        sysbail("cannot write to channel");
    process(cp);
}

/* Write the output queued for the channel and finish it, as the innd main
   loop does once the channel can be written to.  After a goodbye, this
   closes the channel. */
static void
flush_output(CHANNEL *cp)
{
    struct buffer *bp = &cp->Out;
    ssize_t n;

    if (cp->Type == CTfree || bp->left == 0)
        return;
    while (bp->left > 0) {
        n = write(cp->fd, bp->data + bp->used, bp->left);
        if (n <= 0)
            sysbail("cannot write channel output");
        bp->used += n;
        bp->left -= n;
    }
    WCHANremove(cp);
    (*cp->WriteDone)(cp);
}

/* Return the replies of the channel not read yet. */
static char *
read_replies(int fd)
{
    static char buff[1024];
    ssize_t n;

    n = read(fd, buff, sizeof(buff) - 1);
    if (n < 0)
        n = 0;
    buff[n] = '\0';
    return buff;
}

/* Return the article log written from offset start on. */
static char *
read_log(long start)
{
    char *text;
    long end;

    fflush(Log);
    end = ftell(Log);
    if (end < 0)
        sysbail("cannot get log position");
    text = xcalloc(end - start + 1, 1);
    if (fseek(Log, start, SEEK_SET) < 0)
        sysbail("cannot seek in log");
    if (fread(text, 1, end - start, Log) != (size_t) (end - start))
        sysbail("cannot read log");
    if (fseek(Log, 0, SEEK_END) < 0)
        sysbail("cannot seek in log");
    return text;
}

static long
log_position(void)
{
    long pos;

    fflush(Log);
    pos = ftell(Log);
    if (pos < 0)
        sysbail("cannot get log position");
    return pos;
}

/* Build a command for a test article followed by the article. */
static char *
make_xref_article(const char *command, const char *msgid, const char *group,
                  const char *xref)
{
    char *text, *header = NULL;

    if (xref != NULL)
        header = concat("Xref: master ", xref, "\r\n", (char *) 0);
    xasprintf(&text,
              "%s %s\r\n"
              "Path: peer.example.invalid!not-for-mail\r\n"
              "From: test@example.invalid\r\n"
              "Newsgroups: %s\r\n"
              "Date: Mon, 01 Jan 2024 00:00:00 +0000\r\n"
              "Subject: test\r\n"
              "Message-ID: %s\r\n"
              "%s"
              "\r\n"
              "body\r\n"
              ".\r\n",
              command, msgid, group, msgid, header == NULL ? "" : header);
    free(header);
    return text;
}

static char *
make_group_article(const char *command, const char *msgid, const char *group)
{
    return make_xref_article(command, msgid, group, NULL);
}

static char *
make_article(const char *command, const char *msgid)
{
    return make_group_article(command, msgid, "example.test");
}

/* Whether the peer sees the connection closed.  With input left unread on
   the channel's side, its close may also show as a reset. */
static bool
peer_closed(int fd)
{
    char c;
    ssize_t n;

    n = read(fd, &c, 1);
    return n == 0 || (n < 0 && errno == ECONNRESET);
}

/* Send IHAVE with an article that cannot be stored or written to history.
   The reply must be 436 with text and the channel must stay in command state
   and reading, with the article still wanted (checked with CHECK). */
static void
check_ihave(int n, CHANNEL *cp, int fd, const char *msgid, const char *text)
{
    char *article, *expected, *log;
    long logpos;
    bool found;

    article = make_article("IHAVE", msgid);
    logpos = log_position();
    send_string(cp, fd, article);
    xasprintf(&expected, "335 Send it\r\n436 %s\r\n", text);
    ok_string(n, expected, read_replies(fd));
    free(expected);
    ok_int(n + 1, CSgetcmd, cp->State);
    ok(n + 2, cp->Type != CTfree && CHANreading(cp));
    ok(n + 3, !HIScheck(History, msgid));
    xasprintf(&expected, " peer.example.invalid %s 436 %s\n", msgid, text);
    log = read_log(logpos);
    found = strstr(log, expected) != NULL;
    ok(n + 4, found);
    if (!found)
        diag("article log: %s", log);
    free(log);
    free(expected);
    free(article);
}

/* Check that the channel still accepts commands and wants msgid. */
static void
check_wanted(int n, CHANNEL *cp, int fd, const char *msgid)
{
    char *command, *expected;

    xasprintf(&command, "CHECK %s\r\n", msgid);
    xasprintf(&expected, "238 %s Send it\r\n", msgid);
    send_string(cp, fd, command);
    ok_string(n, expected, read_replies(fd));
    free(expected);
    free(command);
}

/* Send two TAKETHIS commands with their articles in a single write, the
   first of which cannot be stored or written to history.  The channel must
   queue 400 with text, stop reading, and close once the reply is written,
   so that the peer sees the connection closed.  The second article must get
   no reply, not be posted and not be logged. */
static void
check_takethis(int n, CHANNEL *cp, int fd, const char *first,
               const char *second, const char *text)
{
    char *data, *one, *two, *expected, *log;
    long logpos;
    bool found;

    one = make_article("TAKETHIS", first);
    two = make_article("TAKETHIS", second);
    data = concat(one, two, (char *) 0);
    logpos = log_position();
    send_string(cp, fd, data);
    ok_int(n, CSwritegoodbye, cp->State);
    ok(n + 1, cp->Type != CTfree && !CHANreading(cp));
    flush_output(cp);
    xasprintf(&expected, "400 %s\r\n", text);
    ok_string(n + 2, expected, read_replies(fd));
    free(expected);
    ok(n + 3, cp->Type == CTfree);
    ok(n + 4, peer_closed(fd));
    ok(n + 5, !HIScheck(History, first));
    ok(n + 6, !HIScheck(History, second));
    xasprintf(&expected, " peer.example.invalid %s 400 %s\n", first, text);
    log = read_log(logpos);
    found = strstr(log, expected) != NULL;
    ok(n + 7, found);
    if (!found)
        diag("article log: %s", log);
    found = strstr(log, second) == NULL;
    ok(n + 8, found);
    if (!found)
        diag("article log: %s", log);
    free(log);
    free(expected);
    free(data);
    free(two);
    free(one);
}

/* Replace the descriptor through which hisv6 writes the history text file
   with a read-only descriptor for the same file, so that the next history
   write fails with EBADF.  hisv6 also reads the file through a read-only
   descriptor of its own, so the writer is the only descriptor for that file
   open for writing.  A broken pipe would give EPIPE, but hisv6 then seeks
   back to the line start, which can fail on a pipe with ESPIPE; a seek on
   the read-only file succeeds and leaves errno alone.  Store a copy of the
   original descriptor in saved. */
static void
break_history(int *saved)
{
    struct stat histst, st;
    int fd, flags, found, readonly;

    if (stat(histpath, &histst) < 0)
        sysbail("cannot stat %s", histpath);
    found = -1;
    for (fd = 0; fd < fdlimit; fd++) {
        if (fstat(fd, &st) < 0 || st.st_dev != histst.st_dev
            || st.st_ino != histst.st_ino)
            continue;
        flags = fcntl(fd, F_GETFL);
        if (flags < 0 || (flags & O_ACCMODE) == O_RDONLY)
            continue;
        if (found >= 0)
            bail("history %s open for writing more than once", histpath);
        found = fd;
    }
    if (found < 0)
        bail("history %s not open for writing", histpath);
    readonly = open(histpath, O_RDONLY);
    if (readonly < 0)
        sysbail("cannot open %s", histpath);
    *saved = dup(found);
    if (*saved < 0)
        sysbail("cannot duplicate history descriptor");
    if (dup2(readonly, found) < 0)
        sysbail("cannot replace history descriptor");
    close(readonly);
}

/* Close history while its writer is still the read-only descriptor, so that
   the line left in the stdio buffer by the failed write cannot reach the
   file, then reopen history.  The close fails on that flush, so its result
   is ignored. */
static void
restore_history(int saved)
{
    HISclose(History);
    close(saved);
    History = HISopen(histpath, "hisv6", HIS_RDWR);
    if (History == NULL)
        bail("cannot reopen history %s", histpath);
}

/* Include a bad number after a valid one, and a group we don't carry.
   Storage and overview receive the entire original Xref. */
static const char *const invalid_xrefs[] = {
    "cached:+5",
    "cached:-5",
    "cached:0",
    "cached:000",
    "cached:",
    "cached:x5",
    "cached:5x",
    "cached:2147483648",
    "cached:18446744073709551616",
    "cached:50 example.test:+5",
    "cached:51\r\n\texample.test:2147483648",
    "missing:+5 cached:52",
    "cached:53 missing",
    ":5 cached:54",
    "cached:55 missing:4294967297",
};

static void
check_xrefslave(int n)
{
    NEWSGROUP *cached = NGfind("cached");
    NEWSGROUP *other = NGfind("example.test");
    CHANNEL *cp;
    TOKEN token;
    char *article, *msgid, *expected;
    int fds[2];
    size_t i;

    innconf->xrefslave = true;
    free(innconf->ovmethod);
    innconf->ovmethod = xstrdup("tradindexed");
    free(innconf->pathoverview);
    innconf->pathoverview = xstrdup(tmpdir);
    if (!OVopen(OV_READ | OV_WRITE)
        || !OVgroupadd(cached->Name, 1, 0, (char *) "y")
        || !OVgroupadd(other->Name, 1, 0, (char *) "y"))
        bail("cannot initialize overview for xrefslave");

    /* A malformed primary number must not become a retryable tradspool
       failure.  Without remembertrash a corrected offer is still wanted. */
    innconf->remembertrash = false;
    cp = new_channel(fds);
    article = make_xref_article("IHAVE", "<xref-ihave@example.invalid>",
                                "spool", "spool:+5");
    send_string(cp, fds[1], article);
    free(article);
    ok_string(n++,
              "335 Send it\r\n437 Xref header field \"master spool:+5\""
              " invalid in xrefslave mode\r\n",
              read_replies(fds[1]));
    check_wanted(n++, cp, fds[1], "<xref-ihave@example.invalid>");
    end_channel(cp, fds[1]);

    /* With remembertrash, remember only the rejected Message-ID. */
    innconf->remembertrash = true;
    cp = new_channel(fds);
    for (i = 0; i < ARRAY_SIZE(invalid_xrefs); i++) {
        ARTNUM cached_last = cached->Last, other_last = other->Last;

        xasprintf(&msgid, "<xref-%lu@example.invalid>", (unsigned long) i);
        article =
            make_xref_article("TAKETHIS", msgid, "cached", invalid_xrefs[i]);
        send_string(cp, fds[1], article);
        xasprintf(&expected, "439 %s\r\n", msgid);
        ok_string(n++, expected, read_replies(fds[1]));
        ok(n++, !was_stored);
        ok(n++, HIScheck(History, msgid)
                    && !HISlookup(History, msgid, NULL, NULL, NULL, NULL));
        ok(n++, cached->Last == cached_last && other->Last == other_last);
        free(expected);
        free(article);
        free(msgid);
    }

    /* A folded crosspost with leading zeroes and the largest legal number
       still reaches both groups through the real overview writer. */
    article = make_xref_article("TAKETHIS", "<xref-ok@example.invalid>",
                                "cached,example.test",
                                "cached:00000000000000056 missing:2\r\n"
                                "\texample.test:2147483647");
    send_string(cp, fds[1], article);
    free(article);
    ok_string(n++, "239 <xref-ok@example.invalid>\r\n", read_replies(fds[1]));
    ok(n++, was_stored && in_spool(overview_token));
    ok(n++, cached->Last == 56 && other->Last == NNTP_MAXARTNUM);
    ok(n++, OVgetartinfo(cached->Name, 56, &token)
                && memcmp(&token, &overview_token, sizeof(token)) == 0);
    ok(n++, OVgetartinfo(other->Name, NNTP_MAXARTNUM, &token)
                && memcmp(&token, &overview_token, sizeof(token)) == 0);
    end_channel(cp, fds[1]);
    OVclose();
}

/* A trusted cancel must not record a timecaf removal that failed.
   A directory at the CAF path prevents removal even as root. */
static void
check_cancel(int n)
{
    const char *id = "<cancel-cached@example.invalid>";
    TOKEN token = TextToToken("@040200000000000100000000000000000000@");
    char *path = concatpath(tmpdir, "timecaf-02/00/0000.CF");
    char *log = concatpath(tmpdir, "cancels.tombstone");
    ARTDATA data = {0};
    int i;

    innconf->enableoverview = false;
    innconf->expiretombstone = true;
    if (!MakeDirectory(path, true)
        || !HISwrite(History, id, Now.tv_sec, Now.tv_sec, 0, &token))
        bail("cannot prepare cached cancellation");
    for (i = 0; i < 2; i++) {
        innconf->immediatecancel = (i != 0);
        errors_capture();
        ARTcancel(&data, id, true);
        errors_uncapture();
        ok(n++, errors != NULL && strstr(errors, "cannot cancel") != NULL);
        ok(n++, access(log, F_OK) < 0 && errno == ENOENT);
    }
    if (rmdir(path) < 0)
        sysbail("cannot unblock CAF file");
    ARTcancel(&data, id, true);
    ok(n++, access(log, F_OK) == 0);
    free(path);
    free(log);
}

int
main(void)
{
#if DO_PERL
    char empty_filter[] = "/dev/null";
#endif
    bool value = true;
    char *article, *text;
    size_t half;
    int fds[2];
    int saved;
    CHANNEL *cp;

    test_init(60 + 2 + 4 * ARRAY_SIZE(invalid_xrefs) + 5 + 5);
    alarm(30);

    /* Before innconf_read, which points TMPDIR to pathtmp. */
    Log = tmpfile();
    if (Log == NULL)
        sysbail("cannot create temporary log");

    if (access("../data/etc/inn.conf", F_OK) < 0)
        if (access("data/etc/inn.conf", F_OK) == 0)
            if (chdir("innd") != 0)
                sysbail("cannot cd to innd");
    if (!innconf_read("../data/etc/inn.conf"))
        bail("cannot read inn.conf");
    innconf->logipaddr = false;
    innconf->artcutoff = 0;
    innconf->enableoverview = false;
    message_handlers_notice(0);
    fdlimit = test_channel_limit(64);
    CHANsetup(fdlimit);
    gettimeofday(&Now, NULL);
    WIPsetup();
    buffer_set(&Path, "example.com!others", strlen("example.com!others") + 1);
    Path.used += strlen("example.com!");
    ARTsetup();
#if DO_PERL
    /* The message-ID filter hook needs a Perl interpreter, as in innd. */
    PERLsetup(NULL, empty_filter, "filter_art");
#endif

    /* Use timecaf to exercise cached cancels and tradspool for immediate
       removal, even when immediatecancel is off. */
    if (mkdtemp(tmpdir) == NULL)
        sysbail("cannot create temporary directory");
    test_cleanup_register(cleanup);
    free(innconf->pathetc);
    innconf->pathetc = xstrdup(tmpdir);
    free(innconf->pathdb);
    innconf->pathdb = xstrdup(tmpdir);
    free(innconf->pathspool);
    innconf->pathspool = xstrdup(tmpdir);
    free(innconf->patharticles);
    innconf->patharticles = xstrdup(tmpdir);
    write_file("active", "control 0000000000 0000000001 n\n"
                         "control.cancel 0000000000 0000000001 n\n"
                         "example.test 0000000000 0000000001 y\n"
                         "spool 0000000000 0000000001 y\n"
                         "cached 0000000000 0000000001 y\n"
                         "junk 0000000000 0000000001 n\n");
    write_file("newsfeeds", "ME:*::\n");
    write_file("storage.conf", "method tradspool {\n"
                               "    newsgroups: spool\n"
                               "    class: 1\n"
                               "}\n"
                               "method timecaf {\n"
                               "    newsgroups: cached\n"
                               "    class: 2\n"
                               "}\n"
                               "method trash {\n"
                               "    newsgroups: *\n"
                               "    class: 0\n"
                               "}\n");
    NGparsefile(false);

    histpath = concatpath(tmpdir, "history");
    History = HISopen(histpath, "hisv6", HIS_CREAT | HIS_RDWR);
    if (History == NULL)
        bail("cannot create history %s", histpath);

    /* Each failure counts one I/O error, far fewer than would throttle. */
    ErrorCount = IO_ERROR_COUNT;

    /* The storage API is read only until SMsetup and SMinit are called, so
       SMstore fails. */
    cp = new_channel(fds);
    check_ihave(1, cp, fds[1], "<ihave-store@example.invalid>",
                "Can't store article");
    check_wanted(6, cp, fds[1], "<ihave-store@example.invalid>");
    end_channel(cp, fds[1]);

    cp = new_channel(fds);
    check_takethis(7, cp, fds[1], "<take-store-1@example.invalid>",
                   "<take-store-2@example.invalid>", "Can't store article");
    end_channel(cp, fds[1]);

    /* Store articles in the trash, and make history writes fail, capturing
       the warnings of the failed writes.  syslog changes errno meanwhile, so
       the reply must use the errno saved before syslog. */
    if (!SMsetup(SM_RDWR, &value) || !SMinit())
        bail("cannot set up storage");
    xasprintf(&text, "Can't write history, %s", strerror(EBADF));

    cp = new_channel(fds);
    errors_capture();
    break_history(&saved);
    syslog_changes_errno = true;
    check_ihave(16, cp, fds[1], "<ihave-history@example.invalid>", text);
    syslog_changes_errno = false;
    restore_history(saved);
    errors_uncapture();
    message_handlers_notice(0);
    check_wanted(21, cp, fds[1], "<ihave-history@example.invalid>");
    end_channel(cp, fds[1]);

    cp = new_channel(fds);
    errors_capture();
    break_history(&saved);
    syslog_changes_errno = true;
    check_takethis(22, cp, fds[1], "<take-history-1@example.invalid>",
                   "<take-history-2@example.invalid>", text);
    syslog_changes_errno = false;
    restore_history(saved);
    errors_uncapture();
    message_handlers_notice(0);
    end_channel(cp, fds[1]);

    /* With history working again, the article offered again is accepted. */
    cp = new_channel(fds);
    article = make_article("TAKETHIS", "<take-history-1@example.invalid>");
    send_string(cp, fds[1], article);
    ok_string(31, "239 <take-history-1@example.invalid>\r\n",
              read_replies(fds[1]));
    ok(32, HIScheck(History, "<take-history-1@example.invalid>"));

    /* Offered once more, it is a duplicate, refused without closing. */
    send_string(cp, fds[1], article);
    ok_string(33, "439 <take-history-1@example.invalid>\r\n",
              read_replies(fds[1]));
    ok_int(34, CSgetcmd, cp->State);
    ok(35, cp->Type != CTfree && CHANreading(cp));
    end_channel(cp, fds[1]);
    free(article);

    /* Step the wall clock between the two halves of an accepted article. */
    cp = new_channel(fds);
    article = make_article("TAKETHIS", "<take-step@example.invalid>");
    half = strlen(article) / 2;
    if (write(fds[1], article, half) != (ssize_t) half)
        sysbail("cannot write to channel");
    process(cp);
    Now.tv_sec += 3600;
    send_string(cp, fds[1], article + half);
    Now.tv_sec -= 3600;
    ok_string(36, "239 <take-step@example.invalid>\r\n", read_replies(fds[1]));
    ok_int(37, 0, cp->ArtMax);
    end_channel(cp, fds[1]);

    free(article);

    /* A total overview rejection would leave a non-self-expiring article
       without an expiry path under group-based expiry.  Reject it
       permanently and remove it from storage. */
    innconf->enableoverview = true;
    innconf->groupbaseexpiry = true;
    innconf->remembertrash = false;
    overview_result = OVADDREJECTED;

    cp = new_channel(fds);
    article = make_group_article("TAKETHIS",
                                 "<overview-reject@example.invalid>", "spool");
    send_string(cp, fds[1], article);
    ok_string(38, "439 <overview-reject@example.invalid>\r\n",
              read_replies(fds[1]));
    ok(39, !HIScheck(History, "<overview-reject@example.invalid>"));
    ok(40, was_stored && !in_spool(overview_token));
    ok_int(41, CSgetcmd, cp->State);
    ok(42, cp->Type != CTfree && CHANreading(cp));
    end_channel(cp, fds[1]);
    free(article);

    cp = new_channel(fds);
    article = make_group_article("IHAVE", "<overview-ihave@example.invalid>",
                                 "spool");
    send_string(cp, fds[1], article);
    ok_string(43, "335 Send it\r\n437 Can't store overview\r\n",
              read_replies(fds[1]));
    ok(44, !HIScheck(History, "<overview-ihave@example.invalid>"));
    ok(45, was_stored && !in_spool(overview_token));
    ok_int(46, CSgetcmd, cp->State);
    ok(47, cp->Type != CTfree && CHANreading(cp));
    end_channel(cp, fds[1]);
    free(article);

    /* Self-expiring storage does not rely on overview for expiry. */
    cp = new_channel(fds);
    article = make_article("TAKETHIS", "<overview-self@example.invalid>");
    send_string(cp, fds[1], article);
    ok_string(48, "239 <overview-self@example.invalid>\r\n",
              read_replies(fds[1]));
    ok(49, HIScheck(History, "<overview-self@example.invalid>"));
    ok(50, SMprobe(SELFEXPIRE, &overview_token, NULL));
    end_channel(cp, fds[1]);
    free(article);

    /* Keep partial crossposts so the stored records still refer to a live
       article.  This does not guarantee eventual expiry. */
    overview_result = OVADDPARTIAL;
    cp = new_channel(fds);
    article = make_group_article(
        "TAKETHIS", "<overview-partial@example.invalid>", "spool");
    send_string(cp, fds[1], article);
    ok_string(51, "239 <overview-partial@example.invalid>\r\n",
              read_replies(fds[1]));
    ok(52, HIScheck(History, "<overview-partial@example.invalid>"));
    ok(53, was_stored && in_spool(overview_token));
    end_channel(cp, fds[1]);
    free(article);

    /* With storage class expiry, the article can expire via history. */
    innconf->groupbaseexpiry = false;
    overview_result = OVADDREJECTED;
    cp = new_channel(fds);
    article = make_group_article("TAKETHIS",
                                 "<overview-class@example.invalid>", "spool");
    send_string(cp, fds[1], article);
    ok_string(54, "239 <overview-class@example.invalid>\r\n",
              read_replies(fds[1]));
    ok(55, HIScheck(History, "<overview-class@example.invalid>"));
    ok(56, was_stored && in_spool(overview_token));
    end_channel(cp, fds[1]);
    free(article);

    /* With remembertrash enabled, keep the Message-ID without a token.
       timecaf queues cancels, so the article would still be readable
       here if immediatecancel did not flush the queue. */
    innconf->groupbaseexpiry = true;
    innconf->remembertrash = true;
    innconf->immediatecancel = true;
    cp = new_channel(fds);
    article = make_group_article(
        "TAKETHIS", "<overview-cached@example.invalid>", "cached");
    send_string(cp, fds[1], article);
    ok_string(57, "439 <overview-cached@example.invalid>\r\n",
              read_replies(fds[1]));
    ok(58, HIScheck(History, "<overview-cached@example.invalid>"));
    ok(59, !HISlookup(History, "<overview-cached@example.invalid>", NULL, NULL,
                      NULL, NULL));
    ok(60, was_stored && !in_spool(overview_token));
    end_channel(cp, fds[1]);
    free(article);

    check_xrefslave(61);
    check_cancel(61 + 2 + 4 * ARRAY_SIZE(invalid_xrefs) + 5);

    free(text);
    ICDclose();
    free(errors);
    return 0;
}
