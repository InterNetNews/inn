/*  Test suite for storing overview data based on the Xref header field.
**
**  Written by Russ Allbery in 2005.
**
**  Various bug fixes, code and documentation improvements since then
**  in 2005-2010, 2014, 2015, 2018, 2021, 2026.
*/

#include "portable/system.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <sys/uio.h>

#include "inn/buffer.h"
#include "inn/innconf.h"
#include "inn/libinn.h"
#include "inn/messages.h"
#include "inn/ov.h"
#include "inn/overview.h"
#include "inn/storage.h"
#include "inn/vector.h"
#include "inn/wire.h"
#include "tap/basic.h"

/* Used as the artificial token for all articles inserted into overview. */
static const TOKEN faketoken = {1, 1, ""};

/* An article in wire format which has two Xref header fields. */
static const char two_xref[] = "Path: news.example.com!not-for-mail\r\n"
                               "Newsgroups: example.test1\r\n"
                               "Subject: Two Xref header fields\r\n"
                               "From: user@example.com\r\n"
                               "Date: Sat, 06 Mar 2004 21:40:54 -0800\r\n"
                               "Message-ID: <example-5@example.com>\r\n"
                               "Xref: news.example.com example.test1:5\r\n"
                               "Xref: other.example.com example.test2:7\r\n"
                               "\r\n"
                               "This is a test of Xref parsing.\r\n"
                               ".\r\n";

/* Build a stripped-down innconf struct that contains only those settings that
   the overview backend cares about. */
static void
fake_innconf(void)
{
    innconf = xmalloc(sizeof(*innconf));
    memset(innconf, 0, sizeof(*innconf));
    innconf->articlemmap = true;
    innconf->enableoverview = true;
    innconf->groupbaseexpiry = true;
    innconf->keepmmappedthreshold = 1024;
    innconf->nfsreader = false;
    innconf->overcachesize = 20;
    innconf->ovgrouppat = NULL;
    innconf->ovmethod = xstrdup("tradindexed");
    innconf->patharticles = xstrdup("spool");
    innconf->pathdb = xstrdup("db");
    innconf->pathetc = xstrdup("etc");
    innconf->pathoverview = xstrdup("ov-tmp");
    innconf->pathspool = xstrdup("spool");
    innconf->pathrun = xstrdup("ov-tmp");
    innconf->storeonxref = true;
    innconf->tradindexedmmap = true;
    innconf->wireformat = false;
}

/* Initialize the overview database. */
static struct overview *
overview_init(void)
{
    if (system("/bin/rm -rf ov-tmp spool") < 0)
        sysdie("Cannot rm ov-tmp spool");
    if (mkdir("ov-tmp", 0755))
        sysdie("Cannot mkdir ov-tmp");
    if (mkdir("spool", 0755))
        sysdie("Cannot mkdir spool");
    return overview_open(OV_READ | OV_WRITE);
}

/* Check to be sure that the line wasn't too long, and then parse the
   beginning of the line from one of our data files.  Returns a vector of
   group/number pairs from the first data element, stores in start a
   pointer to the beginning of the regular overview data, and stores in xref a
   pointer to the beginning of the Xref data (which must be the end of the
   overview record). */
static struct cvector *
overview_data_parse(char *data, char **start, char **xref)
{
    size_t length;
    struct cvector *groups;

    length = strlen(data);
    if (data[length - 1] != '\n')
        die("Line too long in input data");
    data[length - 1] = '\0';

    *start = strchr(data, '\t');
    if (*start == NULL)
        die("No tab found in input data");
    **start = '\0';
    (*start)++;
    groups = cvector_split(data, ',', NULL);
    *xref = strstr(*start, "Xref: ");
    if (*xref == NULL)
        die("No Xref header field found in input data");
    return groups;
}

/* Load overview data from a file.  The first field of each line is a
   comma-separated list of newsgroup name and number pairs, separated by a
   colon, that should correspond to where the Xref data will put this article.
   After storing each line, try to retrieve it and make sure that it was
   stored in the right locations.  Returns the total count of records
   stored. */
static int
overview_load(int n, const char *data, struct overview *overview)
{
    FILE *overdata;
    char buffer[4096];
    char *start, *xref, *p;
    struct cvector *groups;
    const char *group, *result;
    unsigned long artnum;
    size_t count, i;
    void *search;
    struct overview_data article;

    overdata = fopen(data, "r");
    if (overdata == NULL)
        sysdie("Cannot open %s for reading", data);
    count = 0;
    while (fgets(buffer, sizeof(buffer), overdata) != NULL) {
        groups = overview_data_parse(buffer, &start, &xref);
        count += groups->count;

        /* Insert of the data.  Note that we set the arrival time and expires
           time in a deterministic fashion so that we can check later if that
           data is being stored properly. */
        article.overview = start;
        article.overlen = strlen(start);
        article.token = faketoken;
        article.arrived = count;
        article.expires = count;
        ok(n++, overview_add_xref(overview, xref, &article));

        /* Now check each group and article combination to be sure it was
           stored properly. */
        for (i = 0; i < groups->count; i++) {
            group = groups->strings[i];
            p = (char *) strchr(group, ':');
            if (p == NULL)
                die("Malformed data around %s", group);
            *p = '\0';
            artnum = strtoul(p + 1, NULL, 10);
            search = overview_search_open(overview, group, artnum, artnum);
            if (search == NULL
                || !overview_search(overview, search, &article)) {
                ok_block(n, 4, false);
                n += 4;
            } else {
                ok(n++, true);
                ok_int(n++, artnum, article.number);
                result = strchr(article.overview, '\t');
                if (result == NULL)
                    die("Malformed result from overview_search");
                result++;
                ok(n++, memcmp(start, result, strlen(start)) == 0);

                /* The expected size of the overview data is the size of the
                   input data, plus the length of the initial number and tab,
                   plus the CRLF at the end of the line. */
                ok_int(n++, strlen(start) + (result - article.overview) + 2,
                       article.overlen);
            }

            /* Close the search so that the group data it references can be
               released when the cache is reopened after a cancel.  Otherwise,
               the stale mapping of the index file is kept and, on systems
               like OpenBSD where mmap does not see writes, cancelled articles
               would still be visible. */
            if (search != NULL)
                overview_search_close(overview, search);
        }
        cvector_free(groups);
    }
    fclose(overdata);
    return count;
}

/* Verify that the correct total number of records have been stored. */
static void
overview_verify_count(int n, struct overview *overview, int count)
{
    int seen = 0;
    struct overview_group group;

    if (!overview_group(overview, "example.test1", &group))
        die("Cannot get group count for example.test1");
    seen += group.count;
    if (!overview_group(overview, "example.test2", &group))
        die("Cannot get group count for example.test2");
    seen += group.count;
    if (!overview_group(overview, "example.test3", &group))
        die("Cannot get group count for example.test3");
    seen += group.count;
    ok_int(n, count, seen);
}

struct lookup {
    int calls;
    bool found;
};

static bool
has_token(void *cookie, const char *message_id)
{
    struct lookup *lookup = cookie;

    if (strcmp(message_id, "<example-3@example.com>") != 0)
        die("Unexpected Message-ID %s", message_id);
    lookup->calls++;
    return lookup->found;
}

/* Use the article in tradspool to exercise both expiration interfaces.
   A direct stat will always find the article, even if the callback doesn't. */
static void
test_expire(int n, TOKEN token, TOKEN trash)
{
    char group[] = "example.expire";
    struct overview *overview;
    struct overview_group stats = {0, 0, 0, NF_FLAG_OK};
    struct overview_data article = {0};
    struct overview_expire expire = {0};
    struct lookup present = {0, true};
    struct lookup absent = {0, false};
    bool statall;
    ARTNUM low;
    int lo, count = -1;

    innconf->groupbaseexpiry = false;
    innconf->extraoverviewadvertised = vector_new();
    innconf->extraoverviewhidden = vector_new();
    overview = overview_open(OV_READ | OV_WRITE);
    if (overview == NULL || !overview_group_add(overview, group, &stats))
        die("Cannot create group %s", group);
    article.token = token;
    article.overview =
        "Subject\tAuthor\tDate\t<example-3@example.com>\t\t100\t2";
    article.overlen = strlen(article.overview);
    if (!overview_add_xref(overview, "example.expire:1", &article))
        die("Cannot add article to %s", group);

    /* A stat in trash is cheap and always fails.  Only the tradspool
       article should reach the callback. */
    article.token = trash;
    if (!overview_add_xref(overview, "example.expire:2", &article))
        die("Cannot add trash article to %s", group);
    expire.cookie = &present;
    expire.has_token = has_token;
    ok(n++, overview_expire(overview, group, &low, &expire));
    ok_int(n++, 1, present.calls);
    ok(n++, overview_group(overview, group, &stats));
    ok_int(n++, 1, stats.count);
    expire.statall = true;
    expire.cookie = &absent;
    ok(n++, overview_expire(overview, group, &low, &expire));
    ok_int(n++, 0, absent.calls);
    overview_close(overview);

    if (!OVopen(OV_READ | OV_WRITE))
        die("Cannot reopen overview");
    ok(n++, OVexpiregroup(group, &lo, NULL, NULL));
    ok(n++, OVgroupstats(group, NULL, NULL, &count, NULL));
    ok_int(n++, 1, count);
    /* OVSTATALL forces a spool check even with a callback. */
    statall = true;
    ok(n++, OVctl(OVSTATALL, &statall));
    ok(n++, OVexpiregroup(group, &lo, &absent, has_token));
    ok_int(n++, 0, absent.calls);
    statall = false;
    ok(n++, OVctl(OVSTATALL, &statall));
    ok(n++, OVexpiregroup(group, &lo, &absent, has_token));
    ok_int(n++, 1, absent.calls);
    ok(n++, OVgroupstats(group, NULL, NULL, &count, NULL));
    ok_int(n++, 0, count);
    OVclose();
    vector_free(innconf->extraoverviewadvertised);
    vector_free(innconf->extraoverviewhidden);
}

int
main(void)
{
    int n, count;
    struct overview *overview;
    struct overview_group group = {0, 0, 0, NF_FLAG_OK};
    bool value;
    char *article, *wire;
    size_t size;
    ARTHANDLE handle = ARTHANDLE_INITIALIZER;
    TOKEN token, trash, found;
    struct vector *extra;
    struct buffer *overdata;
    char *expected;

    if (access("../data/overview/xref", F_OK) == 0) {
        if (chdir("../data") < 0) {
            sysbail("cannot chdir to ../data");
        }
    } else if (access("data/overview/xref", F_OK) == 0) {
        if (chdir("data") < 0) {
            sysbail("cannot chdir to data");
        }
    } else if (access("tests/data/overview/xref", F_OK) == 0) {
        if (chdir("tests/data") < 0) {
            sysbail("cannot chdir to tests/data");
        }
    }

    /* Seven group/article pairs, four inserts, the count, four cancellation
       checks, seventeen expiration checks, and one rebuilt line check. */
    test_init(7 * 4 + 4 + 5 + 17 + 1);

    fake_innconf();
    overview = overview_init();
    if (!overview_group_add(overview, "example.test1", &group))
        die("Cannot add group example.test1");
    if (!overview_group_add(overview, "example.test2", &group))
        die("Cannot add group example.test2");
    if (!overview_group_add(overview, "example.test3", &group))
        die("Cannot add group example.test3");

    count = overview_load(1, "overview/xref", overview);
    n = count * 4 + 4 + 1;
    overview_verify_count(n++, overview, count);

    /* In order to test cancelling based on Xref header fields, we have to
       store one of the articles into a real storage method to get a token.
       Cheat on where the article is stored, since overview doesn't care. */
    value = true;
    if (!SMsetup(SM_RDWR, &value))
        die("Cannot set up storage manager");
    if (!SMinit())
        die("Cannot initialize storage manager: %s", SMerrorstr);
    article = ReadInFile("articles/xref", NULL);
    if (article == NULL)
        sysdie("Cannot read articles/xref");
    wire = wire_from_native(article, strlen(article), &size);
    if (wire == NULL)
        sysdie("Cannot convert articles/xref to wire format");
    free(article);
    handle.type = TOKEN_EMPTY;
    handle.data = wire;
    handle.iov = xmalloc(sizeof(struct iovec));
    handle.iov->iov_base = wire;
    handle.iov->iov_len = size;
    handle.iovcnt = 1;
    handle.len = size;
    handle.groups = (char *) "example.test:1";
    handle.groupslen = strlen("example.test:1");
    token = SMstore(handle);
    if (token.type == TOKEN_EMPTY)
        die("Cannot store article: %s", SMerrorstr);
    handle.groups = (char *) "example.trash:2";
    handle.groupslen = strlen("example.trash:2");
    trash = SMstore(handle);
    if (trash.type == TOKEN_EMPTY)
        die("Cannot store article in trash: %s", SMerrorstr);
    free(wire);
    free(handle.iov);
    ok(n++, overview_cancel_xref(overview, token));
    ok(n++, !overview_token(overview, "example.test1", 4, &found));
    ok(n++, !overview_token(overview, "example.test3", 2, &found));
    ok(n++, overview_token(overview, "example.test3", 3, &found));
    overview_close(overview);
    test_expire(n, token, trash);
    n += 17;

    /* Overview data built from an article which has two Xref header fields
       must contain the first one, which is the one used everywhere else. */
    extra = vector_new();
    vector_add(extra, "Xref");
    overdata = overview_build(5, two_xref, strlen(two_xref), extra, NULL);
    buffer_append(overdata, "", 1);
    xasprintf(&expected,
              "5\tTwo Xref header fields\tuser@example.com\t"
              "Sat, 06 Mar 2004 21:40:54 -0800\t<example-5@example.com>\t\t"
              "%lu\t\tXref: news.example.com example.test1:5\r\n",
              (unsigned long) strlen(two_xref));
    ok_string(n++, expected, overdata->data);
    free(expected);
    buffer_free(overdata);
    vector_free(extra);

    if (system("/bin/rm -rf ov-tmp spool") < 0)
        sysdie("Cannot rm ov-tmp spool");
    return 0;
}
