/*
**  Test suite for innd log and feed output record boundaries.
**
**  A bare CR or LF in a header field body must not start another line in
**  the news log or another record in a file or channel feed.
*/

#include "portable/system.h"

#include "inn/buffer.h"
#include "inn/innconf.h"
#include "inn/libinn.h"
#include "tap/basic.h"

#include "../../innd/innd.h"

/* Create enough of an innconf struct for ARTlogreject.  logipaddr is false
   and there is no Path header field, so the feed site is "localhost". */
static void
fake_innconf(void)
{
    innconf = xmalloc(sizeof(*innconf));
    memset(innconf, 0, sizeof(*innconf));
    innconf->logipaddr = false;
}


/* Count the newlines in a string. */
static int
count_newlines(const char *p, size_t length)
{
    size_t i;
    int count = 0;

    for (i = 0; i < length; i++)
        if (p[i] == '\n')
            count++;
    return count;
}


/* Set a header field body in an article.  The value is copied with a trailing
   "\r\n" so that HDR_PARSE_START can cut it. */
static void
set_header(ARTDATA *data, int header, const char *value)
{
    HDRCONTENT *hc = data->HdrContent;
    char *copy;

    xasprintf(&copy, "%s\r\n", value);
    hc[header].Value = copy;
    hc[header].Length = (int) strlen(value);
    hc[header].LastChar = '\r';
}


/* Return the record written to a buffered file feed. */
static char *
feed_record(const char *flags, ARTDATA *data)
{
    SITE site = {0};
    char *record;

    site.Name = "test";
    site.Type = FTfile;
    site.Buffered = true;
    site.Flushpoint = 1024 * 1024;
    strlcpy(site.FileFlags, flags, sizeof(site.FileFlags));
    SITEsend(&site, data);
    record = xstrndup(site.Buffer.data + site.Buffer.used, site.Buffer.left);
    free(site.Buffer.data);
    return record;
}


/* Send a single header field body through a file feed. */
static char *
feed_field(const char *flags, int header, const char *value)
{
    ARTDATA data = {0};
    char *record;

    set_header(&data, header, value);
    record = feed_record(flags, &data);
    free(data.HdrContent[header].Value);
    return record;
}


int
main(void)
{
    static const CHANNEL CHANnull;
    ARTDATA data = {0};
    char replic[] = "a.b:1\r\n c.d:2";
    const char headers[] = "Subject: a\r\n b\r\nX-Test: a\nb\rc\r\n\r\n";
    CHANNEL *cp;
    char *record;
    char line[1024];
    size_t length;

    plan(11);
    fake_innconf();

    /* News log: bare LF bytes in the Message-ID and rejection reason. */
    Log = tmpfile();
    if (Log == NULL)
        sysbail("cannot create temporary log");
    cp = xmalloc(sizeof(*cp));
    *cp = CHANnull;
    set_header(&cp->Data, HDR__MESSAGE_ID, "<a@b>\nX");
    ARTlogreject(cp, "437 bad\ninjected");
    fflush(Log);
    rewind(Log);
    length = fread(line, 1, sizeof(line) - 1, Log);
    line[length] = '\0';
    is_int(1, count_newlines(line, length), "news log: one line");
    is_int(1, strstr(line, " <a@b>?X 437 bad?injected\n") != NULL,
           "news log: LF bytes masked");
    free(cp->Data.HdrContent[HDR__MESSAGE_ID].Value);
    free(cp);
    fclose(Log);
    Log = NULL;

    /* Feed records: bare LF, bare CR and CRLF in a header field body. */
    record = feed_field("D", HDR__DISTRIBUTION, "world\nunexpected");
    is_int(1, count_newlines(record, strlen(record)),
           "WD bare LF: one record");
    is_string("world unexpected\n", record, "WD bare LF replaced");
    free(record);
    record = feed_field("D", HDR__DISTRIBUTION, "x\ry");
    is_string("x y\n", record, "WD bare CR replaced");
    free(record);
    record = feed_field("D", HDR__DISTRIBUTION, "x\r\ny");
    is_string("x y\n", record, "WD CRLF replaced");
    free(record);

    /* Ordinary values are unchanged. */
    record = feed_field("D", HDR__DISTRIBUTION, "world,local");
    is_string("world,local\n", record, "WD ordinary value unchanged");
    free(record);

    /* Unfold continuation lines without adding to their whitespace. */
    record = feed_field("N", HDR__NEWSGROUPS, "a.b,\r\n c.d,\r\n\te.f");
    is_string("a.b, c.d,\te.f\n", record, "WN preserves space and tab");
    free(record);

    /* ARTassignnumbers can fold a long Xref between groups. */
    data.Replic = replic;
    data.ReplicLength = strlen(replic);
    record = feed_record("R", &data);
    is_string("a.b:1 c.d:2\n", record, "WR unfolds the replication list");
    free(record);

    /* ARTstore includes the blank line before the body.  WH preserves it
       and the folded header, then the feed adds its record terminator. */
    buffer_set(&data.Headers, headers, sizeof(headers) - 1);
    record = feed_record("H", &data);
    is_int(5, count_newlines(record, strlen(record)),
           "WH preserves the header separator and record terminator");
    is_string("Subject: a\n b\nX-Test: a b c\n\n\n", record,
              "WH keeps folds and replaces bare line endings");
    free(record);
    free(data.Headers.data);

    return 0;
}
