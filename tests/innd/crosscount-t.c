/*
**  Test newsfeeds limits and control article handling.
*/

#include "portable/system.h"

#include "inn/timer.h"

static void track_timer_start(unsigned int);

#if defined(DO_PERL)
#    define PLartfilter crosscount_PLartfilter
#endif
#if defined(DO_PYTHON)
#    define PYartfilter crosscount_PYartfilter
#endif
#define SMstore  crosscount_SMstore
#define TMRstart track_timer_start
#include "../../innd/art.c"
#undef TMRstart
#undef SMstore
#if defined(DO_PERL)
#    undef PLartfilter
#endif
#if defined(DO_PYTHON)
#    undef PYartfilter
#endif

#define LIBTEST_NEW_FORMAT 1
#include "tap/basic.h"

#if defined(DO_PERL)
char *
crosscount_PLartfilter(const ARTDATA *data UNUSED, char *body UNUSED,
                       long length UNUSED, int lines UNUSED)
{
    return NULL;
}
#endif

#if defined(DO_PYTHON)
char *
crosscount_PYartfilter(const ARTDATA *data UNUSED, char *body UNUSED,
                       long length UNUSED, int lines UNUSED)
{
    return NULL;
}
#endif

static char tmpdir[] = "crosscount-XXXXXX";
static char *histpath;
static struct buffer stored_article;
static bool capture_article;
static unsigned int cancel_dispatches;

/* ARTcancel starts this timer before checking the Message-ID or policy. */
static void
track_timer_start(unsigned int timer)
{
    if (timer == TMR_ARTCNCL)
        cancel_dispatches++;
    TMRstart(timer);
}

/* Capture the article assembled by ARTstore without requiring a spool. */
TOKEN
crosscount_SMstore(ARTHANDLE article)
{
    TOKEN token = {1, 1, ""};
    int i;

    if (!capture_article)
        bail("unexpected article storage");
    for (i = 0; i < article.iovcnt; i++)
        buffer_append(&stored_article, article.iov[i].iov_base,
                      article.iov[i].iov_len);
    return token;
}

static bool
sent(int limit, int groupcount, int followcount)
{
    static ARTDATA data;
    static SITE site;
    const char *hops[] = {NULL};

    memset(&data, 0, sizeof(data));
    memset(&site, 0, sizeof(site));
    data.Groupcount = groupcount;
    data.Followcount = followcount;
    site.Name = "test";
    site.Sendit = true;
    site.Master = NOSITE;
    site.Funnel = NOSITE;
    site.Crosscount = limit;
    Sites = &site;
    nSites = 1;

    ARTpropagate(&data, hops, 0, NULL, false, false, false);
    Sites = NULL;
    nSites = 0;
    return site.Sendit;
}

/* Check feed selection after parsing Path and Distribution fields. */
static bool
feed_accepts_for_site(const char *path, const char *distribution,
                      const char *name, int limit)
{
    ARTDATA data = {0};
    SITE site = {0};
    char local[] = "!local";
    char mycorp[] = "!mycorp";
    char *excluded[] = {local, mycorp, NULL};
    int hops;
    bool accepted;

    hops = ARTparsepath(path, strlen(path), &data.Path, NULL);
    ARTparsedist(distribution, strlen(distribution), &data.Distribution);
    site.Name = name;
    site.Sendit = true;
    site.Master = NOSITE;
    site.Funnel = NOSITE;
    site.Hops = limit;
    site.Distributions = excluded;
    Sites = &site;
    nSites = 1;
    ARTpropagate(&data, (const char **) data.Path.List, hops,
                 data.Distribution.List, false, false, false);
    accepted = site.Sendit;
    Sites = NULL;
    nSites = 0;
    free(data.Path.Data);
    free(data.Path.List);
    free(data.Distribution.Data);
    free(data.Distribution.List);
    return accepted;
}

static bool
feed_accepts(const char *path, const char *distribution)
{
    return feed_accepts_for_site(path, distribution, "test", 3);
}

/* Free the portions of a channel allocated while parsing and posting an
   article. */
static void
free_channel(CHANNEL *cp)
{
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

/* ARTpost sets the Path flags before rejecting the missing group.  Exercise
   both writers with those flags and the original header field body. */
#define test_cluster_path(path, stored, feed) \
    check_cluster_path(path, stored, feed, #path)

static void
check_cluster_path(const char *path, const char *stored, const char *feed,
                   const char *description)
{
    static unsigned int sequence;
    struct buffer saved_path = Path, saved_cluster = Pathcluster;
    bool saved_xrefslave = innconf->xrefslave;
    CHANNEL *cp = xcalloc(1, sizeof(*cp));
    SITE site = {0};
    char *article, *expected, *actual;
    size_t length;

    memset(&Path, 0, sizeof(Path));
    memset(&Pathcluster, 0, sizeof(Pathcluster));
    buffer_set(&Path, "node!", 5);
    Path.used = 5;
    buffer_set(&Pathcluster, "edge!", 5);
    Pathcluster.used = 5;
    innconf->xrefslave = true;
    xasprintf(&article,
              "Path: %s\r\n"
              "From: test@example.invalid\r\n"
              "Newsgroups: missing.invalid\r\n"
              "Date: Mon, 01 Jan 2024 00:00:00 +0000\r\n"
              "Subject: test\r\n"
              "Message-ID: <cluster-%u@example.invalid>\r\n"
              "Xref: node missing.invalid:1\r\n"
              "\r\nbody\r\n.\r\n",
              path, ++sequence);
    cp->Type = CTnntp;
    cp->State = CSgetheader;
    length = strlen(article);
    buffer_resize(&cp->In, length);
    memcpy(cp->In.data, article, length);
    cp->In.used = length;
    free(article);
    ARTprepare(cp);
    ARTparse(cp);
    if (cp->State != CSgotarticle || ARTpost(cp)
        || strstr(cp->Error, "Nonexistent newsgroup") == NULL)
        bail("Path %s did not reach group validation: %s", description,
             cp->Error);

    buffer_set(&stored_article, NULL, 0);
    capture_article = true;
    ARTstore(cp, false);
    capture_article = false;
    xasprintf(&expected, "Path: %s\r\nFrom:", stored);
    actual = xstrndup(stored_article.data, strlen(expected));
    is_string(expected, actual, "stored Path for %s", description);
    free(expected);
    free(actual);

    site.Name = "test";
    site.Type = FTfile;
    site.Buffered = true;
    site.Flushpoint = 1024 * 1024;
    strlcpy(site.FileFlags, "P", sizeof(site.FileFlags));
    SITEsend(&site, &cp->Data);
    xasprintf(&expected, "%s\n", feed);
    actual = xstrndup(site.Buffer.data + site.Buffer.used, site.Buffer.left);
    is_string(expected, actual, "WP Path for %s", description);
    free(expected);
    free(actual);
    free(site.Buffer.data);
    free_channel(cp);
    free(Path.data);
    free(Pathcluster.data);
    Path = saved_path;
    Pathcluster = saved_cluster;
    innconf->xrefslave = saved_xrefslave;
}

/* Store an article containing the given header fields after Newsgroups,
   with a locally generated Xref.  Check the stored header fields after
   Path, which ARTstore rewrites separately: expected replaces the given
   fields and trailer follows the last received header field. */
static void
check_stored_fields(const char *fields, const char *expected,
                    const char *trailer, const char *description)
{
    static unsigned int sequence;
    CHANNEL *cp = xcalloc(1, sizeof(*cp));
    char *article, *wanted, *actual;
    const char *start;
    size_t length, end;

    xasprintf(&article,
              "Path: peer.example.invalid!not-for-mail\r\n"
              "From: test@example.invalid\r\n"
              "Newsgroups: missing.invalid\r\n"
              "%s"
              "Subject: test\r\n"
              "Message-ID: <stored-%u@example.invalid>\r\n"
              "Date: Mon, 01 Jan 2024 00:00:00 +0000\r\n"
              "\r\nbody\r\n.\r\n",
              fields, ++sequence);
    cp->Type = CTnntp;
    cp->State = CSgetheader;
    length = strlen(article);
    buffer_resize(&cp->In, length);
    memcpy(cp->In.data, article, length);
    cp->In.used = length;
    free(article);
    ARTprepare(cp);
    ARTparse(cp);
    if (cp->State != CSgotarticle || ARTpost(cp)
        || strstr(cp->Error, "Nonexistent newsgroup") == NULL)
        bail("%s did not reach group validation: %s", description, cp->Error);

    /* ARTassignnumbers would build this for an existing group. */
    free(cp->Data.Xref);
    cp->Data.Xref = xstrdup("node missing.invalid:1\r\n");
    cp->Data.XrefLength = strlen(cp->Data.Xref);
    buffer_set(&stored_article, NULL, 0);
    capture_article = true;
    ARTstore(cp, false);
    capture_article = false;

    for (end = 0; end + 4 <= stored_article.left; end++)
        if (memcmp(stored_article.data + end, "\r\n\r\n", 4) == 0)
            break;
    if (end + 4 > stored_article.left)
        bail("%s: stored article has no header end", description);
    actual = xstrndup(stored_article.data, end + 2);
    start = strstr(actual, "\r\nFrom: ");
    xasprintf(&wanted,
              "From: test@example.invalid\r\n"
              "Newsgroups: missing.invalid\r\n"
              "%s"
              "Subject: test\r\n"
              "Message-ID: <stored-%u@example.invalid>\r\n"
              "Date: Mon, 01 Jan 2024 00:00:00 +0000\r\n"
              "%s",
              expected, sequence, trailer);
    is_string(wanted, start == NULL ? actual : start + 2,
              "stored header fields for %s", description);
    free(wanted);
    free(actual);
    free_channel(cp);
}

/* Check the group selected by ignorenewsgroups and the feed-limit counts.
   The selected group is intentionally absent, so verifygroups tells us
   which group ARTpost used without requiring storage setup. */
static bool
control_counts_for_group(const char *command, const char *followup,
                         int groupcount, int followcount,
                         const char *expected_group)
{
    static unsigned int sequence;
    static const CHANNEL null_channel;
    CHANNEL *cp;
    char *article, *expected_error, *followup_header;
    size_t length;

    if (followup == NULL)
        followup_header = xstrdup("");
    else
        xasprintf(&followup_header, "Followup-To: %s\r\n", followup);
    xasprintf(&article,
              "Path: peer.example.invalid!not-for-mail\r\n"
              "From: test@example.invalid\r\n"
              "Newsgroups: one.invalid,two.invalid,three.invalid,"
              "four.invalid\r\n"
              "Date: Mon, 01 Jan 2024 00:00:00 +0000\r\n"
              "Subject: test\r\n"
              "Message-ID: <crosscount-%u@example.invalid>\r\n"
              "%s"
              "Control: %s\r\n"
              "\r\n"
              "body\r\n"
              ".\r\n",
              ++sequence, followup_header, command);
    free(followup_header);

    cp = xmalloc(sizeof(*cp));
    *cp = null_channel;
    cp->Type = CTnntp;
    cp->State = CSgetheader;
    length = strlen(article);
    buffer_resize(&cp->In, length);
    memcpy(cp->In.data, article, length);
    cp->In.used = length;
    ARTprepare(cp);
    ARTparse(cp);
    if (cp->State != CSgotarticle)
        bail("control article did not parse: %s", cp->Error);
    if (ARTpost(cp))
        bail("control article with a nonexistent group was accepted");

    free(article);
    xasprintf(&expected_error, "Nonexistent newsgroup \"%s\"", expected_group);
    if (strstr(cp->Error, expected_error) == NULL) {
        diag("expected rejection for %s, got %s", expected_group, cp->Error);
        free(expected_error);
        free_channel(cp);
        return false;
    }
    free(expected_error);
    if (cp->Data.Groupcount != groupcount
        || cp->Data.Followcount != followcount) {
        diag("control counts are %d/%d, expected %d/%d", cp->Data.Groupcount,
             cp->Data.Followcount, groupcount, followcount);
        free_channel(cp);
        return false;
    }
    free_channel(cp);
    return true;
}

static bool
control_counts(const char *command, const char *followup, int groupcount,
               int followcount)
{
    return control_counts_for_group(command, followup, groupcount, followcount,
                                    "target.invalid");
}

/* Check that a folded Newsgroups field contains two groups, not a phantom
   group made from its CRLF. */
static bool
folded_newsgroups(void)
{
    char field[] = "one.example\r\n\t,\r\n two.example";
    LISTBUFFER groups = {0};
    int count;
    bool okay;

    count = NGsplit(field, sizeof(field) - 1, &groups);
    okay = count == 2 && strcmp(groups.List[0], "one.example") == 0
           && strcmp(groups.List[1], "two.example") == 0;
    if (!okay)
        diag("folded Newsgroups field split into %d groups", count);
    free(groups.Data);
    free(groups.List);
    return okay;
}

/* With docancels set to all, a cancel for an article that hasn't arrived
   yet records its Message-ID in history. */
static void
test_cancels(void)
{
    ARTDATA data = {0};
    unsigned int calls;

    data.Posted = Now.tv_sec;
    innconf->docancels = xstrdup("all");
    cancel_dispatches = 0;
    ARTcontrol(&data, "cancel <plain@example.invalid>", NULL);
    is_int(1, cancel_dispatches, "ordinary cancel is dispatched");
    ok(HIScheck(History, "<plain@example.invalid>"), "ordinary cancel");
    ARTcontrol(&data, "  cancel <leading@example.invalid>", NULL);
    ok(HIScheck(History, "<leading@example.invalid>"),
       "extra whitespace before cancel");
    ARTcontrol(&data, "CaNcEl\r\n\t<fold@example.invalid>", NULL);
    ok(HIScheck(History, "<fold@example.invalid>"),
       "fold between cancel and the Message-ID");
    ARTcontrol(&data, "cancel <trailing@example.invalid>\r\n ", NULL);
    ok(HIScheck(History, "<trailing@example.invalid>"),
       "fold after the cancel Message-ID");
    ARTcontrol(&data, "cancel <extra@example.invalid>\r\n extra", NULL);
    ok(!HIScheck(History, "<extra@example.invalid>"),
       "extra text after the Message-ID invalidates the cancel");
    ARTcontrol(&data, "cancel<separator@example.invalid>", NULL);
    ok(!HIScheck(History, "<separator@example.invalid>"),
       "cancel requires whitespace before the Message-ID");
    calls = cancel_dispatches;
    ARTcontrol(&data, "cancel", NULL);
    is_int(calls, cancel_dispatches, "bare cancel is not dispatched");

    free(innconf->docancels);
    innconf->docancels = xstrdup("none");
    ARTcontrol(&data, " cancel\r\n <disabled@example.invalid>", NULL);
    ok(!HIScheck(History, "<disabled@example.invalid>"),
       "a folded cancel still honors docancels");
    free(innconf->docancels);
    innconf->docancels = NULL;
}

/* Remove the temporary hisv6 files. */
static void
remove_history(void)
{
    static const char *const suffixes[] = {"", ".dir", ".index", ".hash",
                                           ".pag"};
    char *path;
    size_t i;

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
    rmdir(tmpdir);
}

int
main(void)
{
    char control[512];

    innconf = xcalloc(1, sizeof(*innconf));
    innconf->artcutoff = 0;
    innconf->ignorenewsgroups = true;
    innconf->logipaddr = false;
    innconf->pathetc = xstrdup("../data/etc");
    innconf->verifygroups = true;
    innconf->extraoverviewadvertised = vector_new();
    innconf->extraoverviewhidden = vector_new();
    Log = fopen("/dev/null", "w");
    if (Log == NULL)
        sysbail("cannot open /dev/null");
    if (mkdtemp(tmpdir) == NULL)
        sysbail("cannot create temporary directory");
    histpath = concatpath(tmpdir, "history");
    History = HISopen(histpath, "hisv6", HIS_CREAT | HIS_RDWR);
    if (History == NULL)
        sysbail("cannot create history %s", histpath);
    gettimeofday(&Now, NULL);
    buffer_set(&Path, "example.com!others", strlen("example.com!others") + 1);
    Path.used += strlen("example.com!");
    ARTsetup();

    plan(79);

    ok(sent(30, 1, 5), "count below the limit is sent");
    ok(!sent(30, 1, 6), "count above the limit is held back");
    ok(!sent(30, 1, 46341), "signed overflow cannot bypass the limit");
    ok(!sent(30, 1, 65536), "zero low word cannot bypass the limit");
    ok(!sent(INT_MAX, 1, 46341), "large limit still rejects larger count");
    ok(sent(0, 1, 65536), "zero disables the crosspost limit");

    ok(!feed_accepts("one!two!three", "local,mycorp"),
       "excluded distributions with an unfolded header");
    ok(!feed_accepts("one!two!three", "local,\r\n mycorp"),
       "folded distribution does not bypass exclusions");
    ok(!feed_accepts("one!two!three", "local,\n mycorp"),
       "native-format folded distribution does not bypass exclusions");
    ok(!feed_accepts("one!two!three", "local\r\n ,mycorp"),
       "fold before a distribution comma does not bypass exclusions");
    ok(feed_accepts("one!two!three", "elsewhere"),
       "three hops are within the feed limit");
    ok(feed_accepts("one!two!\r\n three", "elsewhere"),
       "folded Path stays within the three-hop limit");
    ok(feed_accepts("one!two!\n three", "elsewhere"),
       "native-format folded Path stays within the hop limit");
    ok(feed_accepts("one!two\r\n !three", "elsewhere"),
       "fold before a Path delimiter does not add a hop");
    ok(feed_accepts("one!two\n !three", "elsewhere"),
       "native-format fold before a delimiter does not add a hop");
    ok(feed_accepts("one!two !three", "elsewhere"),
       "space before a Path delimiter does not add a hop");
    ok(!feed_accepts("one!!two!three", "elsewhere"),
       "Path double bang still counts an empty hop");
    ok(feed_accepts("one two!three", "elsewhere"),
       "whitespace-only Path separation fits a three-hop limit");
    ok(!feed_accepts_for_site("one two!three", "elsewhere", "test", 2),
       "whitespace-only Path separation exceeds a two-hop limit");
    ok(!feed_accepts_for_site("one two!three", "elsewhere", "two", 3),
       "whitespace-only Path separation preserves the second host");

    ok(control_counts("newgroup target.invalid", NULL, 1, 1),
       "newgroup without Followup-To counts its target once");
    ok(control_counts("rmgroup target.invalid", "poster", 1, 0),
       "rmgroup preserves a poster Followup-To");
    ok(control_counts("newgroup target.invalid", "one,two,three", 1, 3),
       "newgroup preserves an explicit Followup-To count");
    ok(control_counts(" newgroup target.invalid", NULL, 1, 1),
       "leading whitespace is ignored for newgroup");
    ok(control_counts(" rmgroup target.invalid", NULL, 1, 1),
       "leading whitespace is ignored for rmgroup");
    ok(control_counts("newgroup\r\n target.invalid", NULL, 1, 1),
       "newgroup recognizes a fold after the command");
    ok(control_counts("rmgroup \r\n\ttarget.invalid", NULL, 1, 1),
       "rmgroup skips folding whitespace before the target");
    ok(control_counts("newgroup target.invalid\r\n moderated", NULL, 1, 1),
       "newgroup stops at folding whitespace after the target");
    /* The old 256-byte buffer held the entire field, including whitespace. */
    snprintf(control, sizeof(control), "newgroup%233starget.invalid", "");
    ok(control_counts(control, NULL, 1, 1), "255-byte Control body");
    snprintf(control, sizeof(control), "newgroup%234starget.invalid", "");
    ok(control_counts(control, NULL, 1, 1),
       "256-byte Control body preserves the last byte of the target");
    snprintf(control, sizeof(control), "rmgroup%256starget.invalid", "");
    ok(control_counts(control, "poster", 1, 0),
       "rmgroup finds a target beyond the first 255 bytes");
    ok(control_counts_for_group("newgroup", NULL, 4, 4, "one.invalid"),
       "bare newgroup uses the Newsgroups header");
    ok(control_counts_for_group("rmgroup", NULL, 4, 4, "one.invalid"),
       "bare rmgroup uses the Newsgroups header");
    snprintf(control, sizeof(control), "newgroup%247s", "");
    ok(control_counts_for_group(control, NULL, 4, 4, "one.invalid"),
       "blank-padded newgroup has no target");
    snprintf(control, sizeof(control), "rmgroup%248s", "");
    ok(control_counts_for_group(control, NULL, 4, 4, "one.invalid"),
       "blank-padded rmgroup has no target");
    ok(control_counts_for_group("newgroup ,", NULL, 4, 4, "one.invalid"),
       "newgroup with an empty target uses the Newsgroups header");
    ok(control_counts_for_group("rmgroup ,", "poster", 4, 0, "one.invalid"),
       "rmgroup with an empty target preserves Followup-To");
    ok(control_counts_for_group("newgroup ,target.invalid", NULL, 4, 4,
                                "one.invalid"),
       "newgroup does not select a target after a leading comma");
    ok(control_counts_for_group("rmgroup ,target.invalid", NULL, 4, 4,
                                "one.invalid"),
       "rmgroup does not select a target after a leading comma");
    ok(control_counts_for_group("newgroup\r\n\t,target.invalid", "poster", 4,
                                0, "one.invalid"),
       "newgroup skips folding whitespace before an empty target");
    ok(control_counts_for_group("rmgroup \r\n ,", NULL, 4, 4, "one.invalid"),
       "rmgroup skips folding whitespace before an empty target");
    ok(folded_newsgroups(), "folding whitespace does not add a group");
    test_cancels();

    test_cluster_path("edge!src!tail", "edge!node!src!tail",
                      "edge!node!src!tail");
    test_cluster_path("\r\n edge!src!tail", "edge!node!src!tail",
                      "edge!node!src!tail");
    test_cluster_path("  edge!src!tail", "edge!node!src!tail",
                      "edge!node!src!tail");
    test_cluster_path("edge\r\n !src!tail", "edge!node!src!tail",
                      "edge!node!src!tail");
    test_cluster_path("edge!\r\n src!tail", "edge!node!\r\n src!tail",
                      "edge!node! src!tail");
    test_cluster_path("\tEdGe \t!src!tail", "edge!node!src!tail",
                      "edge!node!src!tail");
    test_cluster_path("edge", "edge!node!edge", "edge!node!edge");
    test_cluster_path("edge!", "edge!node!", "edge!node!");
    test_cluster_path("edg", "edge!node!edg", "edge!node!edg");
    test_cluster_path("edge ", "edge!node!edge ", "edge!node!edge ");
    test_cluster_path("other!edge!tail", "edge!node!other!edge!tail",
                      "edge!node!other!edge!tail");
    test_cluster_path("edge!!src", "edge!node!!src", "edge!node!!src");

    /* Without xrefslave, an empty received Xref is replaced in place and an
       empty Bytes field is dropped, like fields with content. */
    check_stored_fields("Xref: \r\n", "Xref: node missing.invalid:1\r\n", "",
                        "an empty Xref field");
    check_stored_fields("Bytes: \r\n", "", "Xref: node missing.invalid:1\r\n",
                        "an empty Bytes field");
    check_stored_fields("Bytes: \r\nXref: \r\n",
                        "Xref: node missing.invalid:1\r\n", "",
                        "empty Bytes and Xref fields");
    check_stored_fields("Xref: other.example.invalid example.test:7\r\n"
                        "Bytes: 42\r\n",
                        "Xref: node missing.invalid:1\r\n", "",
                        "Xref and Bytes fields with content");

    ARTclose();
    remove_history();
    free(Path.data);
    free(stored_article.data);
    fclose(Log);
    vector_free(innconf->extraoverviewadvertised);
    vector_free(innconf->extraoverviewhidden);
    free(innconf->pathetc);
    free(innconf);
    return 0;
}
