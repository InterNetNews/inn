/*
**  Test newsfeeds limits and control article handling.
*/

#include "portable/system.h"

#if defined(DO_PERL)
#    define PLartfilter crosscount_PLartfilter
#endif
#if defined(DO_PYTHON)
#    define PYartfilter crosscount_PYartfilter
#endif
#include "../../innd/art.c"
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
                      const char *name)
{
    ARTDATA data = {0};
    SITE site = {0};
    char local[] = "!local";
    char mycorp[] = "!mycorp";
    char *excluded[] = {local, mycorp, NULL};
    int hops;
    bool accepted;

    hops = ARTparsepath(path, strlen(path), &data.Path);
    ARTparsedist(distribution, strlen(distribution), &data.Distribution);
    site.Name = name;
    site.Sendit = true;
    site.Master = NOSITE;
    site.Funnel = NOSITE;
    site.Hops = 3;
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
    return feed_accepts_for_site(path, distribution, "test");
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

/* Check the group selected by ignorenewsgroups and the feed-limit counts.
   The control target is intentionally absent, so verifygroups tells us
   which group ARTpost used without requiring storage setup. */
static bool
control_counts(const char *command, const char *followup, int groupcount,
               int followcount)
{
    static unsigned int sequence;
    static const CHANNEL null_channel;
    CHANNEL *cp;
    char *article, *followup_header;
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
        bail("control article with a nonexistent target was accepted");

    free(article);
    if (strstr(cp->Error, "Nonexistent newsgroup \"target.invalid\"")
        == NULL) {
        diag("expected rejection for target.invalid, got %s", cp->Error);
        free_channel(cp);
        return false;
    }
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

    data.Posted = Now.tv_sec;
    innconf->docancels = xstrdup("all");
    ARTcontrol(&data, "cancel <plain@example.invalid>", NULL);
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

    plan(37);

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
       "whitespace-only Path separation still counts two hosts");
    ok(!feed_accepts_for_site("one two!three", "elsewhere", "two"),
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
    snprintf(control, sizeof(control), "newgroup\r\n%231starget.invalid", "");
    ok(control_counts(control, NULL, 1, 1), "255-byte Control body");
    snprintf(control, sizeof(control), "newgroup\r\n%232starget.invalid", "");
    ok(control_counts(control, NULL, 1, 1),
       "256-byte Control body preserves the last byte of the target");
    snprintf(control, sizeof(control), "rmgroup%256starget.invalid", "");
    ok(control_counts(control, "poster", 1, 0),
       "rmgroup finds a target beyond the first 255 bytes");
    ok(folded_newsgroups(), "folding whitespace does not add a group");
    test_cancels();

    ARTclose();
    remove_history();
    free(Path.data);
    fclose(Log);
    vector_free(innconf->extraoverviewadvertised);
    vector_free(innconf->extraoverviewhidden);
    free(innconf->pathetc);
    free(innconf);
    return 0;
}
