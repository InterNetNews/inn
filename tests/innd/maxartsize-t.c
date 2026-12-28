/*
**  Test suite for oversized articles on an innd NNTP channel.
**
**  Articles larger than maxartsize are sent through a socket pair to the real
**  channel reader.  The reply, notice, article log line and rejected size
**  must use the size of the whole article, its Message-ID must be remembered,
**  the stream must stay in sync, and the input buffer must remain bounded.
**  The article log line must also preserve the configured peer name when
**  incoming.conf is reloaded while the article is being received.  An article
**  that ends after the server has been paused or throttled is rejected
**  without a history write, since history is closed by then.
*/

#include "portable/system.h"

#include "portable/socket.h"
#include <poll.h>
#ifdef HAVE_SYS_TIME_H
#    include <sys/time.h>
#endif

#include "inn/buffer.h"
#include "inn/fdflag.h"
#include "inn/history.h"
#include "inn/innconf.h"
#include "inn/libinn.h"
#include "inn/messages.h"
#include "tap/basic.h"
#include "tap/messages.h"

#include "../../innd/innd.h"
#include "fakeinnd.h"
#include "innperl.h"

#define MAXARTSIZE 8192
#define WRITESIZE  1024
#define BUFLIMIT   (4 * MAXARTSIZE)

/* Largest number of bytes used in, and largest size of, the input buffer. */
static size_t peakused;
static size_t peaksize;
static char tmpdir[] = "maxartsize-XXXXXX";
static char *histpath;

/* Remove the temporary history and incoming.conf on success or bail. */
static void
cleanup(int success UNUSED, int primary)
{
    static const char *const suffixes[] = {"", ".dir", ".index", ".hash",
                                           ".pag"};
    char *path;
    size_t i;

    if (!primary)
        return;
    if (History != NULL) {
        HISclose(History);
        History = NULL;
    }
    if (histpath != NULL) {
        for (i = 0; i < ARRAY_SIZE(suffixes); i++) {
            path = concat(histpath, suffixes[i], (char *) 0);
            unlink(path);
            free(path);
        }
        free(histpath);
        histpath = NULL;
    }
    path = concatpath(tmpdir, "incoming.conf");
    unlink(path);
    free(path);
    rmdir(tmpdir);
}

/* Let the channel read and process everything sent so far. */
static void
process(CHANNEL *cp)
{
    struct pollfd pfd;

    pfd.fd = cp->fd;
    pfd.events = POLLIN;
    while (poll(&pfd, 1, 0) > 0 && (pfd.revents & POLLIN)) {
        (*cp->Reader)(cp);
        if (cp->In.used > peakused)
            peakused = cp->In.used;
        if (cp->In.size > peaksize)
            peaksize = cp->In.size;
    }
}

/* Send length bytes to the channel, WRITESIZE bytes per write. */
static void
send_data(CHANNEL *cp, int fd, const char *data, size_t length)
{
    size_t n;

    while (length > 0) {
        n = length < WRITESIZE ? length : WRITESIZE;
        if (write(fd, data, n) != (ssize_t) n)
            sysbail("cannot write to channel");
        process(cp);
        data += n;
        length -= n;
    }
}

static void
send_string(CHANNEL *cp, int fd, const char *data)
{
    send_data(cp, fd, data, strlen(data));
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

/* Fill size bytes (a multiple of 64) with lines of 64 bytes, each starting
   with lead and ending in CRLF. */
static char *
make_lines(size_t size, const char *lead, char fill)
{
    char *text;
    size_t i, n;

    n = strlen(lead);
    text = xmalloc(size + 1);
    for (i = 0; i < size; i += 64) {
        memcpy(text + i, lead, n);
        memset(text + i + n, fill, 62 - n);
        memcpy(text + i + 62, "\r\n", 2);
    }
    text[size] = '\0';
    return text;
}

/* Build the header of a test article, with extra header lines. */
static char *
make_header(const char *msgid, const char *extra)
{
    char *header;

    xasprintf(&header,
              "Path: peer.example.invalid!not-for-mail\r\n"
              "From: test@example.invalid\r\n"
              "Newsgroups: example.test\r\n"
              "Date: Wed, 25 Nov 2026 00:00:00 +0000\r\n"
              "Subject: test\r\n"
              "Message-ID: %s\r\n"
              "%s"
              "\r\n",
              msgid, extra);
    return header;
}

/* Write incoming.conf in dir with one peer, as ctlinnd reload would find it,
   and load it. */
static void
load_peer(const char *dir, const char *label, const char *hostname)
{
    char *path;
    FILE *f;

    path = concatpath(dir, "incoming.conf");
    f = fopen(path, "w");
    if (f == NULL)
        sysbail("cannot create %s", path);
    fprintf(f, "peer %s {\n    hostname: \"%s\"\n}\n", label, hostname);
    if (fclose(f) != 0)
        sysbail("cannot write %s", path);
    free(path);
    RCreadlist();
}

/* Check the notice and the article log line of a rejected article. */
static void
check_logs(int n, const char *peer, const char *msgid, int code, size_t wire,
           long logpos)
{
    char *expected, *text;

    xasprintf(&expected, "internal rejecting huge article (%lu > %d)",
              (unsigned long) wire, MAXARTSIZE);
    ok(n, errors != NULL && strstr(errors, expected) != NULL);
    if (errors == NULL || strstr(errors, expected) == NULL)
        diag("notices: %s", errors != NULL ? errors : "(none)");
    free(expected);

    xasprintf(&expected,
              " %s %s %d Article of %lu bytes exceeds local limit of %d "
              "bytes\n",
              peer, msgid, code, (unsigned long) wire, MAXARTSIZE);
    text = read_log(logpos);
    ok(n + 1, strstr(text, expected) != NULL);
    if (strstr(text, expected) == NULL)
        diag("article log: %s", text);
    free(expected);
    free(text);
}

/* Check the size counted as rejected. */
static void
check_size(int n, const CHANNEL *cp, unsigned long long before, size_t wire)
{
    ok(n, cp->RejectSize - before == wire);
    if (cp->RejectSize - before != wire)
        diag("rejected size %llu, article %lu", cp->RejectSize - before,
             (unsigned long) wire);
}

/* Check the input buffer peak and report it. */
static void
check_peak(int n, const char *what)
{
    diag("%s: input buffer peak %lu bytes used, %lu allocated", what,
         (unsigned long) peakused, (unsigned long) peaksize);
    ok(n, peakused < BUFLIMIT && peaksize < BUFLIMIT);
}

/* Send an oversized article whose terminator arrives after the server has
   left running mode, which closes history as ctlinnd pause and throttle do.
   The last write holds the final tail bytes of the body and the terminator.
   The article must be rejected without an I/O error being counted. */
static void
check_stopped(int n, CHANNEL *cp, int fd, OPERATINGMODE mode,
              const char *msgid, size_t bodysize, size_t tail)
{
    char *command, *header, *body, *end, *expected;
    size_t wire;
    int errorcount;

    xasprintf(&command, "IHAVE %s\r\n", msgid);
    header = make_header(msgid, "");
    body = make_lines(bodysize, "", 'a');
    xasprintf(&end, "%s.\r\n", body + bodysize - tail);
    wire = strlen(header) + bodysize + 3;
    errors_capture();
    send_string(cp, fd, command);
    InndHisClose();
    Mode = mode;
    errorcount = ErrorCount;
    send_string(cp, fd, header);
    send_data(cp, fd, body, bodysize - tail);
    send_string(cp, fd, end);
    errors_uncapture();
    message_handlers_notice(0);
    xasprintf(&expected,
              "335 Send it\r\n"
              "437 Article of %lu bytes exceeds local limit of %d bytes\r\n",
              (unsigned long) wire, MAXARTSIZE);
    ok_string(n, expected, read_replies(fd));
    ok_int(n + 1, errorcount, ErrorCount);
    Mode = OMrunning;
    History = HISopen(histpath, "hisv6", HIS_RDWR);
    if (History == NULL)
        bail("cannot reopen history %s", histpath);
    free(expected);
    free(end);
    free(body);
    free(header);
    free(command);
}

int
main(void)
{
#if DO_PERL
    char empty_filter[] = "/dev/null";
#endif
    const char pipeline_start[] = "\nCHECK <";
    const char pipeline_end[] =
        "@pad.invalid>\r\nCHECK <follow@example.invalid>\r\n";
    const size_t pipeline_prefix =
        sizeof("\nCHECK <") - 1 + sizeof("@pad.invalid>\r\nCHECK ") - 1;
    char *header, *body, *pad, *expected, *tail;
    int fds[2];
    CHANNEL *cp;
    size_t wire, bodysize, message_offset, pipeline_pad;
    unsigned long long rejectsize;
    long logpos;
    struct sockaddr_in *sin;

    test_init(30);
    test_cleanup_register(cleanup);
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
    innconf->maxartsize = MAXARTSIZE;
    innconf->logipaddr = false;
    message_handlers_notice(0);
    CHANsetup(test_channel_limit(64));
    gettimeofday(&Now, NULL);
    WIPsetup();
    buffer_set(&Path, "example.com!others", strlen("example.com!others") + 1);
    Path.used += strlen("example.com!");
    ARTsetup();
#if DO_PERL
    /* The message-ID filter hook needs a Perl interpreter, as in innd. */
    PERLsetup(NULL, empty_filter, "filter_art");
#endif

    if (mkdtemp(tmpdir) == NULL)
        sysbail("cannot create temporary directory");
    histpath = concatpath(tmpdir, "history");
    History = HISopen(histpath, "hisv6", HIS_CREAT | HIS_RDWR);
    if (History == NULL)
        bail("cannot create history %s", histpath);

    /* A channel that needs no authentication. */
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) < 0)
        sysbail("cannot create socket pair");
    if (!fdflag_nonblocking(fds[1], true))
        sysbail("cannot set socket nonblocking");
    cp = NCcreate(fds[0], false, true);
    if (cp == NULL)
        bail("cannot create NNTP channel");

    /* IHAVE with a body of 256 KiB. */
    bodysize = 256 * 1024;
    body = make_lines(bodysize, "", 'a');
    header = make_header("<ihave@example.invalid>", "");
    wire = strlen(header) + bodysize + 3;
    rejectsize = cp->RejectSize;
    logpos = log_position();
    peakused = peaksize = 0;
    errors_capture();
    send_string(cp, fds[1], "IHAVE <ihave@example.invalid>\r\n");
    send_string(cp, fds[1], header);
    send_data(cp, fds[1], body, bodysize);
    send_string(cp, fds[1], ".\r\n");
    errors_uncapture();
    message_handlers_notice(0);
    xasprintf(&expected,
              "335 Send it\r\n"
              "437 Article of %lu bytes exceeds local limit of %d bytes\r\n",
              (unsigned long) wire, MAXARTSIZE);
    ok_string(1, expected, read_replies(fds[1]));
    free(expected);
    check_logs(2, "peer.example.invalid", "<ihave@example.invalid>", 437, wire,
               logpos);
    ok(4, HIScheck(History, "<ihave@example.invalid>"));
    check_size(5, cp, rejectsize, wire);
    check_peak(6, "IHAVE 256 KiB");
    ok_int(7, CSgetcmd, cp->State);
    free(header);
    free(body);

    /* Streaming with a body of 4 MiB.  The terminator arrives one byte per
       read, and its last byte comes in the same write as the next CHECK.  The
       CHECK Message-ID is aligned with the old article header location, so a
       stale header pointer would remember it before processing the command. */
    cp->Streaming = true;
    innconf->remembertrash = true;
    bodysize = 4 * 1024 * 1024;
    body = make_lines(bodysize, "", 'a');
    header = make_header("<stream@example.invalid>", "");
    wire = strlen(header) + bodysize + 3;
    rejectsize = cp->RejectSize;
    logpos = log_position();
    peakused = peaksize = 0;
    errors_capture();
    send_string(cp, fds[1], "TAKETHIS <stream@example.invalid>\r\n");
    send_string(cp, fds[1], header);
    send_data(cp, fds[1], body, 64);
    if (cp->Data.HdrContent[HDR__MESSAGE_ID].Value == NULL)
        bail("article Message-ID header was not parsed");
    message_offset = cp->Data.HdrContent[HDR__MESSAGE_ID].Value - cp->In.data;
    send_data(cp, fds[1], body + 64, bodysize - 66);
    /* The rejection path may consult the parsed headers after subsequent
       pipelined input has reused the channel buffer. */
    ok(8, cp->Data.HdrContent[HDR__MESSAGE_ID].Value == NULL
              && cp->Data.HdrContent[HDR__MESSAGE_ID].Length == 0);
    send_string(cp, fds[1], "\r");
    send_string(cp, fds[1], "\n");
    send_string(cp, fds[1], ".");
    send_string(cp, fds[1], "\r");
    if (message_offset <= cp->In.used + pipeline_prefix)
        bail("cannot align pipelined Message-ID with stale header pointer");
    pipeline_pad = message_offset - cp->In.used - pipeline_prefix;
    tail = xmalloc(sizeof(pipeline_start) - 1 + pipeline_pad
                   + sizeof(pipeline_end) - 1);
    memcpy(tail, pipeline_start, sizeof(pipeline_start) - 1);
    memset(tail + sizeof(pipeline_start) - 1, 'a', pipeline_pad);
    memcpy(tail + sizeof(pipeline_start) - 1 + pipeline_pad, pipeline_end,
           sizeof(pipeline_end) - 1);
    send_data(cp, fds[1], tail,
              sizeof(pipeline_start) - 1 + pipeline_pad + sizeof(pipeline_end)
                  - 1);
    errors_uncapture();
    message_handlers_notice(0);
    xasprintf(&expected,
              "439 <stream@example.invalid>\r\n"
              "238 <%.*s@pad.invalid> Send it\r\n"
              "238 <follow@example.invalid> Send it\r\n",
              (int) pipeline_pad, tail + sizeof(pipeline_start) - 1);
    ok_string(9, expected, read_replies(fds[1]));
    free(expected);
    free(tail);
    check_logs(10, "peer.example.invalid", "<stream@example.invalid>", 439,
               wire, logpos);
    ok(12, HIScheck(History, "<stream@example.invalid>"));
    check_size(13, cp, rejectsize, wire);
    check_peak(14, "TAKETHIS 4 MiB");
    ok_int(15, CSgetcmd, cp->State);
    free(header);
    free(body);
    cp->Streaming = false;

    /* IHAVE whose header alone is larger than maxartsize: 64 KiB of folded
       lines after the Message-ID header field. */
    pad = make_lines(64 * 1024, "\t", 'b');
    memcpy(pad, "X-Pad: ", 7);
    header = make_header("<header@example.invalid>", pad);
    body = make_lines(1024, "", 'a');
    wire = strlen(header) + 1024 + 3;
    rejectsize = cp->RejectSize;
    logpos = log_position();
    peakused = peaksize = 0;
    errors_capture();
    send_string(cp, fds[1], "IHAVE <header@example.invalid>\r\n");
    send_string(cp, fds[1], header);
    send_string(cp, fds[1], body);
    send_string(cp, fds[1], ".\r\n");
    errors_uncapture();
    message_handlers_notice(0);
    xasprintf(&expected,
              "335 Send it\r\n"
              "437 Article of %lu bytes exceeds local limit of %d bytes\r\n",
              (unsigned long) wire, MAXARTSIZE);
    ok_string(16, expected, read_replies(fds[1]));
    free(expected);
    check_logs(17, "peer.example.invalid", "<header@example.invalid>", 437,
               wire, logpos);
    ok(19, HIScheck(History, "<header@example.invalid>"));
    check_size(20, cp, rejectsize, wire);
    check_peak(21, "IHAVE 64 KiB header");
    ok_int(22, CSgetcmd, cp->State);
    free(header);
    free(body);
    free(pad);

    /* IHAVE with a body of 64 KiB from a named peer in incoming.conf, with
       logipaddr true (the default).  incoming.conf is reloaded without that
       peer while the body is being received.  The article log line must keep
       the configured name rather than falling back to the numeric address. */
    innconf->logipaddr = true;
    free(innconf->pathetc);
    innconf->pathetc = xstrdup(tmpdir);
    load_peer(tmpdir, "feeder", "localhost");
    sin = (struct sockaddr_in *) (void *) &cp->Address;
    sin->sin_family = AF_INET;
    sin->sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    bodysize = 64 * 1024;
    body = make_lines(bodysize, "", 'a');
    header = make_header("<reload@example.invalid>", "");
    wire = strlen(header) + bodysize + 3;
    rejectsize = cp->RejectSize;
    logpos = log_position();
    errors_capture();
    send_string(cp, fds[1], "IHAVE <reload@example.invalid>\r\n");
    send_string(cp, fds[1], header);
    send_data(cp, fds[1], body, bodysize / 2);
    load_peer(tmpdir, "other", "127.0.0.2");
    send_data(cp, fds[1], body + bodysize / 2, bodysize / 2);
    send_string(cp, fds[1], ".\r\n");
    errors_uncapture();
    message_handlers_notice(0);
    xasprintf(&expected,
              "335 Send it\r\n"
              "437 Article of %lu bytes exceeds local limit of %d bytes\r\n",
              (unsigned long) wire, MAXARTSIZE);
    ok_string(23, expected, read_replies(fds[1]));
    free(expected);
    check_logs(24, "localhost", "<reload@example.invalid>", 437, wire, logpos);
    free(header);
    free(body);

    /* A reply can finish while the channel is discarding an oversized
       article.  Returning to the read set is a normal state transition. */
    RCHANremove(cp);
    cp->State = CSdiscardarticle;
    cp->WriteDone(cp);
    ok(26, CHANreading(cp));
    cp->State = CSgetcmd;

    /* The server can be paused or throttled while an oversized article is
       still arriving.  With a body of exactly maxartsize, only the last
       write, which also carries the terminator, takes the article over the
       limit, so it is rejected in the read that completes it.  The longer
       body crosses the limit earlier and is discarded incrementally. */
    check_stopped(27, cp, fds[1], OMpaused, "<paused@example.invalid>",
                  MAXARTSIZE, 960);
    check_stopped(29, cp, fds[1], OMthrottled, "<throttled@example.invalid>",
                  2 * MAXARTSIZE, 960);

    close(fds[1]);
    CHANclose(cp, CHANname(cp));
    free(errors);
    return 0;
}
