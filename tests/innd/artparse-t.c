/*
**  Test suite for ARTparse.
**
**  Written by Russ Allbery in 2004.
**
**  Various bug fixes, code and documentation improvements since then
**  in 2004-2007, 2009, 2010, 2014, 2015, 2021, 2022, 2024, 2026.
*/

#include "portable/system.h"

#ifdef HAVE_SYS_TIME_H
#    include <sys/time.h>
#endif

#include "inn/buffer.h"
#include "inn/innconf.h"
#include "inn/libinn.h"
#include "inn/messages.h"
#include "inn/vector.h"
#include "inn/wire.h"
#include "innperl.h"
#include "tap/basic.h"

#include "../../innd/innd.h"

/* A table of paths to articles and corresponding error messages. */
static const struct {
    const char *path;
    const char *error;
} articles[] = {
    {"../data/articles/1",              ""                           },
    {"../data/articles/2",              ""                           },
    {"../data/articles/3",              ""                           },
    {"../data/articles/4",              ""                           },
    {"../data/articles/5",              ""                           },
    {"../data/articles/bad-msgid",      ""                           },
    {"../data/articles/bad-subj",       ""                           },
    {"../data/articles/6",
     "437 Article of 8193 bytes exceeds local limit of 8192 bytes"   },
    {"../data/articles/bad-empty",      "437 Empty headers and body" },
    {"../data/articles/bad-hdr-nospc",
     "437 No colon-space in \"Test:<-he: re\" header field"          },
    {"../data/articles/bad-hdr-space",
     "437 Space before colon in \"Test\" header field"               },
    {"../data/articles/bad-hdr-trunc",
     "437 No colon-space in \"Test:\" header field"                  },
    /* Not an error for a relaying agent. */
    {"../data/articles/bad-long-cont",  ""                           },
    /* Not an error for a relaying agent. */
    {"../data/articles/bad-long-hdr",   ""                           },
    {"../data/articles/bad-no-body",    "437 No body"                },
    {"../data/articles/bad-no-header",  "437 No headers"             },
    {"../data/articles/bad-nul-body",   "437 Nul character in body"  },
    {"../data/articles/bad-nul-header", "437 Nul character in header"}
};

/* Wire-format articles with unusual header and body bytes. */
static const struct {
    const char *article;
    size_t length;
    const char *error;
    int cr_without_lf;
    int lf_without_cr;
    int dot_stuffed;
    int header_lines;
} unusual_articles[] = {
#define TEST_ARTICLE(article, error, cr, lf, dots, lines) \
    {article, sizeof(article) - 1, error, cr, lf, dots, lines}
    TEST_ARTICLE("Test: one\nrest\r\n\r\nbody\r\n.\r\n", "", 0, 1, 0, 1),
    TEST_ARTICLE("Test: one\rrest\r\n\r\nbody\r\n.\r\n", "", 1, 0, 0, 1),
    TEST_ARTICLE("Test: value\r\n\r\nbody\nrest\r\n.\r\n", "", 0, 1, 0, 1),
    TEST_ARTICLE("Test: value\r\n\r\nbody\rrest\r\n.\r\n", "", 1, 0, 0, 1),
    TEST_ARTICLE("Test: one\r\n\nrest: x\r\n\r\nbody\r\n.\r\n", "", 0, 1, 0,
                 2),
    TEST_ARTICLE("Test: one\r\n\rrest: x\r\n\r\nbody\r\n.\r\n", "", 1, 0, 0,
                 2),
    TEST_ARTICLE("Test: one\r\n\nXref: h g:1\r\n\r\nbody\r\n.\r\n", "", 0, 1,
                 0, 2),
    TEST_ARTICLE("Test: one\r\n\0Xref: h g:1\r\n\r\nbody\r\n.\r\n",
                 "437 Nul character in header", 0, 0, 0, 2),
    TEST_ARTICLE(
        "Test: one\r\n continuation\r\n..Dot: value\r\n\r\nbody\r\n.\r\n", "",
        0, 0, 1, 3),
    TEST_ARTICLE("..Dot: value\r\nTest: x\r\n\r\nbody\r\n.\r\n", "", 0, 0, 1,
                 2),
    TEST_ARTICLE("Test: value\r\n\r\n..body\r\n.\r\n", "", 0, 0, 1, 1),
    TEST_ARTICLE("Test: value\r\n\r\n..\r\n..\r\n.\r\n", "", 0, 0, 2, 1),
    TEST_ARTICLE("Test: value\r\n\r\n.\r\n", "", 0, 0, 0, 1),
#undef TEST_ARTICLE
};

/* Create enough of an innconf struct to be able to run ARTparse.  Set
   logipaddr to false so that we don't have to initialize enough in the
   channel to get RChostname working. */
static void
fake_innconf(void)
{
    if (innconf != NULL) {
        free(innconf->pathetc);
        free(innconf);
    }
    innconf = xmalloc(sizeof(*innconf));
    memset(innconf, 0, sizeof(*innconf));
    innconf->logipaddr = false;
    innconf->maxartsize = 8 * 1024;
    innconf->pathetc = xstrdup("../data/etc");
    innconf->extraoverviewadvertised = vector_new();
    innconf->extraoverviewhidden = vector_new();
}

/* Create a fake channel with just enough data filled in to be able to use it
   to test article parsing. */
static CHANNEL *
fake_channel(void)
{
    CHANNEL *cp;
    static const CHANNEL CHANnull;

    cp = xmalloc(sizeof(CHANNEL));
    *cp = CHANnull;
    cp->Type = CTnntp;
    cp->State = CSgetheader;
    return cp;
}

/* Initialize things enough to be able to call ARTparse and friends.  This
   only has to be called once. */
static void
initialize(void)
{
#if DO_PERL
    static char nofilter[] = "/nonexistent";
#endif

    if (access("../data/etc/storage.conf", F_OK) < 0)
        if (access("data/etc/storage.conf", F_OK) == 0)
            if (chdir("innd") != 0)
                sysdie("Cannot cd to innd");
    fake_innconf();
    Log = fopen("/dev/null", "w");
    if (Log == NULL)
        sysdie("Cannot open /dev/null");
    fdreserve(4);
    /* ARTsetup needs to have a proper Path. */
    buffer_set(&Path, "example.com!others", strlen("example.com!others") + 1);
    Path.used += strlen("example.com!");
    ARTsetup();

    /* ARTpost compares the date of an article with the current time. */
    gettimeofday(&Now, NULL);
#if DO_PERL
    /* ARTpost goes through the hook for the Perl filter, which needs a Perl
       interpreter even when no filter is loaded. */
    PERLsetup(NULL, nofilter, "filter_art");
#endif
}

/* Return a pseudo-random offset below 50.  random() is not used since some
   systems like OpenBSD flag it at link time as deterministic; a linear
   congruential generator is enough, and keeps the offsets the same from one
   run to another, like the unseeded random() did. */
static size_t
random_offset(void)
{
    static uint32_t state = 1;

    state = state * 1103515245U + 12345U;
    return (state >> 16) % 50;
}

/* Given the test number, a path to an article and an expected error message
   (which may be ""), create a channel, run the article through ARTparse
   either all at once or, if slow is true, one character at a time, and check
   the result.  If shift is true, shift the start of the article in the buffer
   by a random amount.  Produces five test results. */
static void
ok_article(int n, const char *path, const char *error, bool slow, bool shift)
{
    CHANNEL *cp;
    char *article, *wire, *body;
    size_t i, len, wirelen, offset;
    struct stat st;
    bool okay = true;
    enum channel_state expected;

    article = ReadInFile(path, &st);
    if (article == NULL)
        sysbail("cannot read %s", path);
    len = st.st_size;
    wire = wire_from_native(article, len, &wirelen);
    if (wire == NULL)
        sysbail("cannot convert %s to wire format", path);
    cp = fake_channel();
    offset = shift ? random_offset() : 0;
    cp->Start = offset;
    cp->Next = offset;
    buffer_resize(&cp->In, wirelen + offset);
    memset(cp->In.data, '\0', offset);
    cp->In.used = offset;
    ARTprepare(cp);
    if (slow) {
        for (i = 0; i < wirelen; i++) {
            cp->In.data[i + offset] = wire[i];
            cp->In.used++;
            message_handlers_warn(0);
            ARTparse(cp);
            message_handlers_warn(1, message_log_stderr);
            if (i < wirelen - 1 && cp->State != CSeatarticle)
                if (cp->State != CSgetheader && cp->State != CSgetbody) {
                    okay = false;
                    warn("Bad state %u at %ld", cp->State, (long) i);
                    break;
                }
        }
    } else {
        buffer_append(&cp->In, wire, wirelen);
        cp->In.used = offset + wirelen;
        message_handlers_warn(0);
        ARTparse(cp);
        message_handlers_warn(1, message_log_stderr);
    }
    ok(n++, okay);
    if (wirelen > innconf->maxartsize)
        expected = CSgotlargearticle;
    else if (wirelen == 5)
        expected = CSnoarticle;
    else
        expected = CSgotarticle;
    ok_int(n++, expected, cp->State);
    ok_int(n++, wirelen, cp->Next - cp->Start);
    body = wire_findbody(wire, wirelen);
    if (body != NULL)
        ok_int(n++, body - wire, cp->Data.Body - offset);
    else
        ok_int(n++, cp->Start, cp->Data.Body);
    ok_string(n++, error, cp->Error);
    free(article);
    free(wire);
    free(cp->In.data);
    free(cp->Data.Path.Data);
    free(cp->Data.Path.List);
    free(cp);
}

/* Run a wire-format article with unusual header or body bytes through
   ARTparse.  Produce nine test results. */
static void
ok_unusual_article(int n, const char *wire, size_t len, const char *error,
                   int cr_without_lf, int lf_without_cr, int dot_stuffed,
                   int header_lines, bool slow, bool shift)
{
    CHANNEL *cp;
    char *body;
    size_t i, offset;
    bool okay = true;

    cp = fake_channel();
    offset = shift ? random_offset() : 0;
    cp->Start = offset;
    cp->Next = offset;
    buffer_resize(&cp->In, len + offset);
    memset(cp->In.data, '\0', offset);
    cp->In.used = offset;
    ARTprepare(cp);
    if (slow) {
        for (i = 0; i < len; i++) {
            cp->In.data[i + offset] = wire[i];
            cp->In.used++;
            message_handlers_warn(0);
            ARTparse(cp);
            message_handlers_warn(1, message_log_stderr);
            if (i < len - 1 && cp->State != CSeatarticle)
                if (cp->State != CSgetheader && cp->State != CSgetbody) {
                    okay = false;
                    warn("Bad state %u at %ld", cp->State, (long) i);
                    break;
                }
        }
    } else {
        memcpy(cp->In.data + offset, wire, len);
        cp->In.used = offset + len;
        message_handlers_warn(0);
        ARTparse(cp);
        message_handlers_warn(1, message_log_stderr);
    }
    ok(n++, okay);
    ok_int(n++, CSgotarticle, cp->State);
    ok_int(n++, len, cp->Next - cp->Start);
    body = wire_findbody(wire, len);
    if (body != NULL)
        ok_int(n++, body - wire, cp->Data.Body - offset);
    else
        ok_int(n++, cp->Start, cp->Data.Body);
    ok_string(n++, error, cp->Error);
    ok_int(n++, cr_without_lf, cp->Data.CRwithoutLF);
    ok_int(n++, lf_without_cr, cp->Data.LFwithoutCR);
    ok_int(n++, dot_stuffed, cp->Data.DotStuffedLines);
    ok_int(n++, header_lines, cp->Data.HeaderLines);
    free(cp->In.data);
    free(cp->Data.Path.Data);
    free(cp->Data.Path.List);
    free(cp);
}

/* Given the test number, additional header fields (each of them ending with
   CRLF) and an expected error message, build an article posted to
   example.config with these header fields, run it through ARTparse and
   ARTpost, and check that ARTpost rejects it with that error message.  As the
   active file is not loaded, no newsgroup exists:  ARTpost rejects any
   article at the latest when it looks for its newsgroups.  Produces three
   test results. */
static void
ok_post(int n, const char *fields, const char *error)
{
    CHANNEL *cp;
    char *wire;
    size_t wirelen;

    xasprintf(&wire,
              "Path: news.example.com!not-for-mail\r\n"
              "Newsgroups: example.config\r\n"
              "Subject: Test article\r\n"
              "From: user@example.com\r\n"
              "Date: Sat, 06 Mar 2004 21:39:44 -0800\r\n"
              "Message-ID: <post-%d@example.com>\r\n"
              "%s"
              "\r\n"
              "This is a test article.\r\n"
              ".\r\n",
              n, fields);
    wirelen = strlen(wire);
    cp = fake_channel();
    buffer_resize(&cp->In, wirelen);
    ARTprepare(cp);
    buffer_append(&cp->In, wire, wirelen);
    cp->In.used = wirelen;
    ARTparse(cp);
    ok_int(n++, CSgotarticle, cp->State);
    ok(n++, !ARTpost(cp));
    ok_string(n++, error, cp->Error);
    free(wire);
    free(cp->In.data);
    free(cp->Data.Newsgroups.Data);
    free(cp->Data.Newsgroups.List);
    free(cp->Data.Distribution.Data);
    free(cp->Data.Distribution.List);
    free(cp->Data.Path.Data);
    free(cp->Data.Path.List);
    free(cp->Data.Overview.data);
    free(cp->Data.Headers.data);
    free(cp->Data.Xref);
    free(cp);
}

int
main(void)
{
    static const char *const duplicate_xref[] = {
        "Xref: \r\nXref: news.example.com example.config:1\r\n",
        "Xref: news.example.com example.config:1\r\nXref: \r\n",
        "Xref: \r\nXref: \r\n",
    };
    static const char *const duplicate_bytes[] = {
        "Xref: news.example.com example.config:1\r\n"
        "Bytes: 1\r\nBytes: 2\r\n",
        "Xref: news.example.com example.config:1\r\n"
        "Bytes: \r\nBytes: 1\r\n",
        "Xref: news.example.com example.config:1\r\n"
        "Bytes: 1\r\nBytes: \r\n",
        "Xref: news.example.com example.config:1\r\n"
        "Bytes: \r\nBytes: \r\n",
    };
    size_t i;
    int n = 1;

    test_init(4 + ARRAY_SIZE(articles) * 5 * 4
              + ARRAY_SIZE(unusual_articles) * 9 * 4
              + (5 + 2 * ARRAY_SIZE(duplicate_xref)
                 + 2 * ARRAY_SIZE(duplicate_bytes))
                    * 3);
    /* ARTsetup sorts the table with strcasecmp. */
    for (i = 0; i < ARRAY_SIZE(ARTheaders); i++)
        if (ARTheaders[i].Name == NULL)
            bail("missing name for article header %zu", i);

    /* The former test copy classified these as standard fields. */
    ok_string(n++, "Lines", ARTheaders[HDR__LINES].Name);
    ok_int(n++, HTobs, ARTheaders[HDR__LINES].Type);
    ok_string(n++, "Bytes", ARTheaders[HDR__BYTES].Name);
    ok_int(n++, HTobs, ARTheaders[HDR__BYTES].Type);
    initialize();
    message_handlers_notice(0);

    for (i = 0; i < ARRAY_SIZE(articles); i++) {
        ok_article(n, articles[i].path, articles[i].error, false, false);
        n += 5;
        ok_article(n, articles[i].path, articles[i].error, true, false);
        n += 5;
        ok_article(n, articles[i].path, articles[i].error, false, true);
        n += 5;
        ok_article(n, articles[i].path, articles[i].error, true, true);
        n += 5;
    }
    for (i = 0; i < ARRAY_SIZE(unusual_articles); i++) {
        ok_unusual_article(
            n, unusual_articles[i].article, unusual_articles[i].length,
            unusual_articles[i].error, unusual_articles[i].cr_without_lf,
            unusual_articles[i].lf_without_cr, unusual_articles[i].dot_stuffed,
            unusual_articles[i].header_lines, false, false);
        n += 9;
        ok_unusual_article(
            n, unusual_articles[i].article, unusual_articles[i].length,
            unusual_articles[i].error, unusual_articles[i].cr_without_lf,
            unusual_articles[i].lf_without_cr, unusual_articles[i].dot_stuffed,
            unusual_articles[i].header_lines, true, false);
        n += 9;
        ok_unusual_article(
            n, unusual_articles[i].article, unusual_articles[i].length,
            unusual_articles[i].error, unusual_articles[i].cr_without_lf,
            unusual_articles[i].lf_without_cr, unusual_articles[i].dot_stuffed,
            unusual_articles[i].header_lines, false, true);
        n += 9;
        ok_unusual_article(
            n, unusual_articles[i].article, unusual_articles[i].length,
            unusual_articles[i].error, unusual_articles[i].cr_without_lf,
            unusual_articles[i].lf_without_cr, unusual_articles[i].dot_stuffed,
            unusual_articles[i].header_lines, true, true);
        n += 9;
    }


    /* Check that ARTpost rejects an article which has more than one Xref
       header field, whether xrefslave is set or not.  With verifygroups set,
       an article which is not rejected for that reason is rejected because
       its newsgroup does not exist. */
    innconf->verifygroups = true;
    ok_post(n, "Xref: news.example.com example.config:1\r\n",
            "437 Nonexistent newsgroup \"example.config\"");
    n += 3;
    ok_post(n,
            "Xref: news.example.com example.config:1\r\n"
            "Xref: other.example.com example.test:2\r\n",
            "437 Duplicate \"Xref\" header field");
    n += 3;
    ok_post(n,
            "Xref: news.example.com example.config:1\r\n"
            "Organization: Example\r\n"
            "Xref: other.example.com example.test:2\r\n"
            "Xref: third.example.com example.test:3\r\n",
            "437 Duplicate \"Xref\" header field");
    n += 3;
    innconf->xrefslave = true;
    ok_post(n, "Xref: news.example.com example.config:1\r\n",
            "437 Nonexistent newsgroup \"example.config\"");
    n += 3;
    ok_post(n,
            "Xref: news.example.com example.config:1\r\n"
            "Xref: other.example.com example.test:2\r\n",
            "437 Duplicate \"Xref\" header field");
    n += 3;
    /* Empty fields still count as occurrences, in either order. */
    for (i = 0; i < ARRAY_SIZE(duplicate_xref); i++) {
        innconf->xrefslave = false;
        ok_post(n, duplicate_xref[i], "437 Duplicate \"Xref\" header field");
        n += 3;
        innconf->xrefslave = true;
        ok_post(n, duplicate_xref[i], "437 Duplicate \"Xref\" header field");
        n += 3;
    }
    for (i = 0; i < ARRAY_SIZE(duplicate_bytes); i++) {
        innconf->xrefslave = false;
        ok_post(n, duplicate_bytes[i], "437 Duplicate \"Bytes\" header field");
        n += 3;
        innconf->xrefslave = true;
        ok_post(n, duplicate_bytes[i], "437 Duplicate \"Bytes\" header field");
        n += 3;
    }
    innconf->xrefslave = false;
    return 0;
}
