/*
**  Test suite for storing overview data with OVadd() when the Xref data has
**  about the size of its initial buffer.
**
**  OVadd() copies the Xref data into a static buffer that holds BIG_BUFFER
**  bytes at first, and that it enlarges when the Xref data is longer.  The
**  tests use Xref data of exactly that size, and of a few sizes around it,
**  and check that the data is stored in each group.  Run under a memory
**  checker (such as AddressSanitizer), a write past the end of the buffer is
**  reported.
**
**  The buffer is allocated at the first call, and enlarged by later calls
**  with longer data, so the case of exactly BIG_BUFFER bytes has to come
**  first.  When built with -DOVGROUPPAT, the ovgrouppat setting is also used,
**  which makes OVadd() use a second buffer of the same size.
*/

#define LIBTEST_NEW_FORMAT 1

#include "portable/system.h"

#include <sys/stat.h>

#include "inn/innconf.h"
#include "inn/libinn.h"
#include "inn/macros.h"
#include "inn/messages.h"
#include "inn/options.h"
#include "inn/ov.h"
#include "inn/storage.h"
#include "tap/basic.h"

/* Used as the artificial token for all articles inserted into overview. */
static const TOKEN faketoken = {1, 1, ""};

/* The two newsgroups every article is stored in. */
static const char *const groups[] = {"example.test1", "example.test2"};

/* Build a stripped-down innconf struct that contains only those settings that
   the tradindexed overview method cares about. */
static void
fake_innconf(void)
{
    innconf = xmalloc(sizeof(*innconf));
    memset(innconf, 0, sizeof(*innconf));
    innconf->enableoverview = true;
    innconf->groupbaseexpiry = true;
    innconf->keepmmappedthreshold = 1024;
    innconf->nfsreader = false;
    innconf->overcachesize = 20;
    innconf->ovflushcount = 50;
#ifdef OVGROUPPAT
    innconf->ovgrouppat = xstrdup("example.*");
#else
    innconf->ovgrouppat = NULL;
#endif
    innconf->ovmethod = xstrdup("tradindexed");
    innconf->pathdb = xstrdup("ov-tmp");
    innconf->pathetc = xstrdup("etc");
    innconf->pathoverview = xstrdup("ov-tmp");
    innconf->pathrun = xstrdup("ov-tmp");
    innconf->tradindexedmmap = true;
}

/* Initialize the overview database and add the two groups. */
static void
overview_init(void)
{
    char flag[] = NF_FLAG_OK_STRING;
    size_t i;

    if (system("/bin/rm -rf ov-tmp") < 0)
        sysbail("cannot rm ov-tmp");
    if (mkdir("ov-tmp", 0755))
        sysbail("cannot mkdir ov-tmp");
    if (!OVopen(OV_READ | OV_WRITE))
        bail("cannot open overview");
    for (i = 0; i < ARRAY_SIZE(groups); i++)
        if (!OVgroupadd((char *) groups[i], 0, 0, flag))
            bail("cannot add group %s", groups[i]);
}

/* Build the Xref data: a pair of group and article number for each of the
   two groups, with enough spaces between them to make the data exactly size
   bytes long.  The caller frees the result. */
static char *
make_xref(size_t size, unsigned long artnum)
{
    char *xref;
    size_t first, last;

    first = snprintf(NULL, 0, "%s:%lu", groups[0], artnum);
    last = snprintf(NULL, 0, "%s:%lu", groups[1], artnum);
    if (first + 1 + last > size)
        bail("Xref data of %lu bytes is too short", (unsigned long) size);
    xref = xmalloc(size + 1);
    snprintf(xref, size + 1, "%s:%lu%*s%s:%lu", groups[0], artnum,
             (int) (size - first - last), "", groups[1], artnum);
    return xref;
}

/* Store one article with Xref data of the given size in both groups through
   OVadd(), then retrieve it from each group and compare it with what was
   stored.  OVadd() adds the article number and a tab in front of the
   overview data, and a CRLF at the end. */
static void
check_size(size_t size, unsigned long artnum)
{
    static const char fields[] = "Subject\tuser@example.com\t"
                                 "Sat, 06 Mar 2004 21:39:54 -0800\t"
                                 "<ovadd@example.com>\t\t100\t5\t"
                                 "Xref: news.example.com ";
    char *xref, *data, *expected, *line;
    size_t len, i;
    int length;
    unsigned long overnum;
    TOKEN token;
    time_t arrived;
    void *search;
    OVADDRESULT result;
    bool found, same;

    xref = make_xref(size, artnum);
    len = strlen(fields) + size;
    data = xmalloc(len + 1);
    memcpy(data, fields, strlen(fields));
    memcpy(data + strlen(fields), xref, size + 1);
    free(xref);
    expected = xmalloc(len + 64);
    snprintf(expected, len + 64, "%lu\t%s\r\n", artnum, data);

    result = OVadd(faketoken, data, len, artnum, 0);
    ok(result == OVADDCOMPLETED, "OVadd with %lu bytes of Xref data",
       (unsigned long) size);
    for (i = 0; i < ARRAY_SIZE(groups); i++) {
        found = false;
        same = false;
        search = OVopensearch((char *) groups[i], artnum, artnum);
        if (search != NULL) {
            found =
                OVsearch(search, &overnum, &line, &length, &token, &arrived);
            same = found && overnum == artnum
                   && (size_t) length == strlen(expected)
                   && memcmp(line, expected, length) == 0
                   && memcmp(&token, &faketoken, sizeof(token)) == 0;
            OVclosesearch(search);
        }
        ok(same, "%lu bytes of Xref data stored in %s", (unsigned long) size,
           groups[i]);
    }
    free(expected);
    free(data);
}

int
main(void)
{
    if (access("../data/overview/basic", F_OK) == 0) {
        if (chdir("../data") < 0)
            sysbail("cannot chdir to ../data");
    } else if (access("data/overview/basic", F_OK) == 0) {
        if (chdir("data") < 0)
            sysbail("cannot chdir to data");
    } else if (access("tests/data/overview/basic", F_OK) == 0) {
        if (chdir("tests/data") < 0)
            sysbail("cannot chdir to tests/data");
    }

    /* Three checks for each of the sizes. */
    plan(3 * 6);

    fake_innconf();
    overview_init();

    /* The first call allocates the buffers, so it has to be the one with
       exactly BIG_BUFFER bytes of Xref data. */
    check_size(BIG_BUFFER, 1);

    /* One byte less and more, a short one, a long one that requires the
       buffers to grow, and exactly BIG_BUFFER bytes again. */
    check_size(BIG_BUFFER - 1, 2);
    check_size(BIG_BUFFER + 1, 3);
    check_size(100, 4);
    check_size(3 * BIG_BUFFER, 5);
    check_size(BIG_BUFFER, 6);

    OVclose();
    if (system("/bin/rm -rf ov-tmp") < 0)
        sysbail("cannot rm ov-tmp");
    return 0;
}
