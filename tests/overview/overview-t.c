/* Overview test suite, usable for any of the overview methods.
**
**  Written by Russ Allbery in 2002.
**
**  Various bug fixes, code and documentation improvements since then
**  in 2003-2007, 2009, 2010, 2014-2016, 2018, 2020-2023, 2026.
*/

/* Compile this program with OVTYPE defined to one of the valid overview
   methods (not surrounded in quotes) to generate a binary that tests that
   overview method. */

#include "portable/system.h"

#include <errno.h>
#include <fcntl.h>
#include <sys/ipc.h>
#include <sys/sem.h>
#include <sys/shm.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>

#include "inn/hashtab.h"
#include "inn/innconf.h"
#include "inn/libinn.h"
#include "inn/messages.h"
#include "inn/ov.h"
#include "inn/overview.h"
#include "inn/storage.h"
#include "inn/vector.h"
#include "tap/basic.h"

#include "../storage/buffindexed/buffindexed.h"
#include "../storage/ovinterface.h"
#include "../storage/tradindexed/tradindexed.h"

/* Used to set ovmethod to the value of OVTYPE. */
#define STRING(x)                         XSTRING(x)
#define XSTRING(x)                        (#x)

/* We don't want to use OVadd, since it's too smart for what we're testing.
   It tries to figure out what newsgroup and article number to store the
   article under from the Xref data.  Instead, choose the appropriate direct
   call depending on the overview method we're using.  We need to go through
   two macro redirections since we want to expand the OVTYPE argument. */
#define OV_ADD(type, g, n, t, d, l, a, e) XV_ADD(type, g, n, t, d, l, a, e)
#define XV_ADD(type, g, n, t, d, l, a, e) type##_add(g, n, t, d, l, a, e)

/* Used as the artificial token for all articles inserted into overview. */
static const TOKEN faketoken = {1, 1, ""};

struct group {
    char *group;
    unsigned long count;
    unsigned long low;
    unsigned long high;
};

static const void *
group_key(const void *entry)
{
    const struct group *group = (const struct group *) entry;
    return group->group;
}

static bool
group_eq(const void *key, const void *entry)
{
    const char *first = key;
    const char *second;

    second = ((const struct group *) entry)->group;
    return !strcmp(first, second);
}

static void
group_del(void *entry)
{
    struct group *group = (struct group *) entry;

    free(group->group);
    free(group);
}

/* Build a stripped-down innconf struct that contains only those settings that
   the overview method cares about. */
static void
fake_innconf(void)
{
    if (innconf != NULL) {
        free(innconf->ovmethod);
        free(innconf->pathdb);
        free(innconf->pathetc);
        free(innconf->pathoverview);
        free(innconf->pathrun);
        free(innconf->runasuser);
        free(innconf);
    }
    innconf = xmalloc(sizeof(*innconf));
    memset(innconf, 0, sizeof(*innconf));
    innconf->enableoverview = true;
    innconf->groupbaseexpiry = true;
    innconf->keepmmappedthreshold = 1024;
    innconf->nfsreader = false;
    innconf->overcachesize = 20;
    innconf->ovflushcount = 50;
    innconf->ovgrouppat = NULL;
    innconf->ovmethod = xstrdup(STRING(OVTYPE));
    innconf->pathdb = xstrdup("ov-tmp");
    innconf->pathetc = xstrdup("etc");
    innconf->pathoverview = xstrdup("ov-tmp");
    innconf->pathrun = xstrdup("ov-tmp");
    if (geteuid() == 0)
        innconf->runasuser = xstrdup("root");
    innconf->tradindexedmmap = true;
}

/* Initialize an empty buffindexed buffer. */
static void
overview_init_buffindexed(void)
{
    int fd, i;
    char zero[1024];

    fd = open("ov-tmp/buffer", O_CREAT | O_TRUNC | O_WRONLY, 0666);
    if (fd < 0)
        sysdie("Cannot create ov-tmp/buffer");
    memset(zero, 0, sizeof(zero));
    for (i = 0; i < 1024; i++)
        if (write(fd, zero, sizeof(zero)) < (ssize_t) sizeof(zero))
            sysdie("Cannot write to ov-tmp/buffer");
    close(fd);
}

/* Prepare an empty database for either overview API. */
static void
overview_reset(void)
{
    if (system("/bin/rm -rf ov-tmp") < 0)
        sysdie("Cannot rm ov-tmp");
    if (mkdir("ov-tmp", 0755))
        sysdie("Cannot mkdir ov-tmp");
    if (strcmp(innconf->ovmethod, "buffindexed") == 0)
        overview_init_buffindexed();
}

static bool
overview_init(int fdlimit)
{
    overview_reset();
    if (fdlimit > 0)
        return OVopen_with_fdlimit(OV_READ | OV_WRITE, fdlimit);
    return OVopen(OV_READ | OV_WRITE);
}

/* Check to be sure that the line wasn't too long, and then parse the
   beginning of the line from one of our data files, setting the article
   number (via the passed pointer) and returning a pointer to the beginning of
   the real overview data.  This function nul-terminates the group name and
   leaves it at the beginning of the buffer.  (Ugly interface, but it's just a
   test suite.) */
static char *
overview_data_parse(char *data, unsigned long *artnum)
{
    char *start;

    if (data[strlen(data) - 1] != '\n')
        die("Line too long in input data");

    start = strchr(data, ':');
    if (start == NULL)
        die("No colon found in input data");
    *start = '\0';
    start++;
    *artnum = strtoul(start, NULL, 10);
    if (*artnum == 0)
        die("Cannot parse article number in input data");
    return start;
}

/* Load an empty overview database from a file, in the process populating a
   hash table with each group, the high water mark, and the count of messages
   that should be in the group.  Returns the hash table on success and dies on
   failure.  Takes the name of the data file to load. */
static struct hash *
overview_load(const char *data)
{
    struct hash *groups;
    struct group *group;
    FILE *overview;
    char buffer[4096];
    char flag[] = NF_FLAG_OK_STRING;
    char *start;
    unsigned long artnum;

    /* Run through the overview data.  Each time we see a group, we update our
       stored information about that group, which we'll use for verification
       later.  We store that in a local hash table. */
    groups = hash_create(32, hash_string, group_key, group_eq, group_del);
    if (groups == NULL)
        die("Cannot create a hash table");
    overview = fopen(data, "r");
    if (overview == NULL)
        sysdie("Cannot open %s for reading", data);
    while (fgets(buffer, sizeof(buffer), overview) != NULL) {
        start = overview_data_parse(buffer, &artnum);

        /* See if we've already seen this group.  If not, create it in the
           overview and the hash table; otherwise, update our local hash table
           entry. */
        group = hash_lookup(groups, buffer);
        if (group == NULL) {
            group = xmalloc(sizeof(struct group));
            group->group = xstrdup(buffer);
            group->count = 1;
            group->low = artnum;
            group->high = artnum;
            if (!hash_insert(groups, group->group, group))
                die("Cannot insert %s into hash table", group->group);
            if (!OVgroupadd(group->group, 0, 0, flag))
                die("Cannot insert group %s into overview", group->group);
        } else {
            group->count++;
            group->low = (artnum < group->low) ? artnum : group->low;
            group->high = (artnum > group->high) ? artnum : group->high;
        }

        /* Do the actual insert of the data.  Note that we set the arrival
           time and expires time in a deterministic fashion so that we can
           check later if that data is being stored properly. */
        if (OV_ADD(OVTYPE, group->group, artnum, faketoken, start,
                   strlen(start), artnum * 10,
                   (artnum % 5 == 0) ? artnum * 100 : artnum)
            != OVADDCOMPLETED)
            die("Cannot insert %s:%lu into overview", group->group, artnum);
    }
    fclose(overview);
    return groups;
}

/* Verify that all of the group data looks correct; this is low mark, high
   mark, and article count.  Returns true if all the data is right, false
   otherwise.  This function is meant to be called as a hash traversal
   function, which means that it will be called for each element in our local
   hash table of groups with the group struct as the first argument and a
   pointer to a status as the second argument. */
static void
overview_verify_groups(void *data, void *cookie)
{
    struct group *group = (struct group *) data;
    bool *status = (bool *) cookie;
    int low, high, count, flag;

    if (!OVgroupstats(group->group, &low, &high, &count, &flag)) {
        warn("Unable to get data for %s", group->group);
        *status = false;
        return;
    }
    if ((unsigned long) low != group->low) {
        warn("Low article wrong for %s: %lu != %lu", group->group,
             (unsigned long) low, group->low);
        *status = false;
    }
    if ((unsigned long) high != group->high) {
        warn("High article wrong for %s: %lu != %lu", group->group,
             (unsigned long) high, group->high);
        *status = false;
    }
    if ((unsigned long) count != group->count) {
        warn("Article count wrong for %s: %lu != %lu", group->group,
             (unsigned long) count, group->count);
        *status = false;
    }
    if (flag != NF_FLAG_OK) {
        warn("Flag wrong for %s: %c != %c", group->group, (char) flag,
             NF_FLAG_OK);
        *status = false;
    }
}

/* Verify the components of the overview data for a particular entry. */
static bool
check_data(const char *group, unsigned long artnum, const char *expected,
           const char *seen, int length, TOKEN token)
{
    bool status = true;

    if (strlen(expected) != (size_t) length) {
        warn("Length wrong for %s:%lu: %d != %lu", group, artnum, length,
             (unsigned long) strlen(expected));
        status = false;
    }
    if (memcmp(&token, &faketoken, sizeof(token)) != 0) {
        warn("Token wrong for %s:%lu", group, artnum);
        status = false;
    }
    if (memcmp(expected, seen, length) != 0) {
        warn("Data mismatch for %s:%lu", group, artnum);
        warn("====\n%s\n====\n%s\n====", expected, seen);
        status = false;
    }
    return status;
}

/* Read through the data again, looking up each article as we go and verifying
   that the data stored in overview is the same as the data we put there.  Do
   this two ways each time, once via getartinfo and once via opensearch.
   Return true if everything checks out, false otherwise.  Takes the path to
   the data file. */
static bool
overview_verify_data(const char *data)
{
    FILE *overdata;
    char buffer[4096];
    char *start;
    unsigned long artnum, overnum;
    char *overview;
    int length;
    TOKEN token;
    bool status = true;
    void *search;
    time_t arrived;

    overdata = fopen(data, "r");
    if (overdata == NULL)
        sysdie("Cannot open %s for reading", data);
    while (fgets(buffer, sizeof(buffer), overdata) != NULL) {
        start = overview_data_parse(buffer, &artnum);

        /* Now check that the overview data is correct for that group. */
        if (!OVgetartinfo(buffer, artnum, &token)) {
            warn("No overview data found for %s:%lu", buffer, artnum);
            status = false;
            continue;
        }
        if (memcmp(&token, &faketoken, sizeof(token)) != 0) {
            warn("Token wrong for %s:%lu", buffer, artnum);
            status = false;
        }

        /* Do the same thing, except use search. */
        search = OVopensearch(buffer, artnum, artnum);
        if (search == NULL) {
            warn("Unable to open search for %s:%lu", buffer, artnum);
            status = false;
            continue;
        }
        if (!OVsearch(search, &overnum, &overview, &length, &token,
                      &arrived)) {
            warn("No overview data found for %s:%lu", buffer, artnum);
            status = false;
            OVclosesearch(search);
            continue;
        }
        if (overnum != artnum) {
            warn("Incorrect article number in search for %s:%lu: %lu != %lu",
                 buffer, artnum, overnum, artnum);
            status = false;
        }
        if (!check_data(buffer, artnum, start, overview, length, token))
            status = false;
        if ((unsigned long) arrived != artnum * 10) {
            warn("Arrival time wrong for %s:%lu: %lu != %lu", buffer, artnum,
                 (unsigned long) arrived, artnum * 10);
            status = false;
        }
        if (OVsearch(search, &overnum, &overview, &length, &token, &arrived)) {
            warn("Unexpected article found for %s:%lu", buffer, artnum);
            status = false;
        }
        OVclosesearch(search);
    }
    fclose(overdata);
    return status;
}

/* Try an overview search and verify that all of the data is returned in the
   right order.  The first group mentioned in the provided data file will be
   the group the search is done in, and the search will cover all articles
   from the second article to the second-to-the-last article in the group.
   Returns true if everything checks out, false otherwise. */
static bool
overview_verify_search(const char *data)
{
    unsigned long artnum, overnum, i;
    unsigned long start = 0;
    unsigned long end = 0;
    unsigned long last = 0;
    struct vector *expected;
    char *line, *group;
    FILE *overview;
    char buffer[4096];
    int length;
    TOKEN token;
    void *search;
    time_t arrived;
    bool status = true;

    overview = fopen(data, "r");
    if (overview == NULL)
        sysdie("Cannot open %s for reading", data);
    expected = vector_new();
    if (fgets(buffer, sizeof(buffer), overview) == NULL) {
        fclose(overview);
        die("Unexpected end of file in %s", data);
    }
    overview_data_parse(buffer, &artnum);
    group = xstrdup(buffer);
    while (fgets(buffer, sizeof(buffer), overview) != NULL) {
        line = overview_data_parse(buffer, &artnum);
        if (strcmp(group, buffer) != 0)
            continue;
        vector_add(expected, line);
        if (start == 0)
            start = artnum;
        end = last;
        last = artnum;
    }
    search = OVopensearch(group, start, end);
    if (search == NULL) {
        warn("Unable to open search for %s:%lu", buffer, start);
        free(group);
        vector_free(expected);
        fclose(overview);
        return false;
    }
    i = 0;
    while (OVsearch(search, &overnum, &line, &length, &token, &arrived)) {
        if (!check_data(group, overnum, expected->strings[i], line, length,
                        token))
            status = false;
        if ((unsigned long) arrived != overnum * 10) {
            warn("Arrival time wrong for %s:%lu: %lu != %lu", group, overnum,
                 (unsigned long) arrived, overnum * 10);
            status = false;
        }
        i++;
    }
    OVclosesearch(search);
    if (overnum != end) {
        warn("End of search in %s wrong: %lu != %lu", group, overnum, end);
        status = false;
    }
    if (i != expected->count - 1) {
        warn("Didn't see all expected entries in %s", group);
        status = false;
    }
    free(group);
    vector_free(expected);
    fclose(overview);
    return status;
}

/* Try an overview search and verify that all of the data is returned in the
   right order.  The search will cover everything from article 1 to the
   highest numbered article plus one.  There were some problems with a search
   low water mark lower than the base of the group.  Returns true if
   everything checks out, false otherwise. */
static bool
overview_verify_full_search(const char *data)
{
    unsigned long artnum, overnum, i;
    unsigned long end = 0;
    struct vector *expected;
    char *line;
    char *group = NULL;
    FILE *overview;
    char buffer[4096];
    int length;
    TOKEN token;
    void *search;
    time_t arrived;
    bool status = true;

    overview = fopen(data, "r");
    if (overview == NULL)
        sysdie("Cannot open %s for reading", data);
    expected = vector_new();
    while (fgets(buffer, sizeof(buffer), overview) != NULL) {
        line = overview_data_parse(buffer, &artnum);
        if (group == NULL)
            group = xstrdup(buffer);
        vector_add(expected, line);
        end = artnum;
    }
    search = OVopensearch(group, 1, end + 1);
    if (search == NULL) {
        warn("Unable to open full search for %s", group);
        free(group);
        vector_free(expected);
        fclose(overview);
        return false;
    }
    i = 0;
    while (OVsearch(search, &overnum, &line, &length, &token, &arrived)) {
        if (!check_data(group, overnum, expected->strings[i], line, length,
                        token))
            status = false;
        if ((unsigned long) arrived != overnum * 10) {
            warn("Arrival time wrong for %s:%lu: %lu != %lu", group, overnum,
                 (unsigned long) arrived, overnum * 10);
            status = false;
        }
        i++;
    }
    OVclosesearch(search);
    if (overnum != end) {
        warn("End of search in %s wrong: %lu != %lu", group, overnum, end);
        status = false;
    }
    if (i != expected->count) {
        warn("Didn't see all expected entries in %s", group);
        status = false;
    }
    free(group);
    vector_free(expected);
    fclose(overview);
    return status;
}

/* With the index cache kept, as nnrpd keeps it, look up each group's high
   water mark and one article past it.  The second lookup must fail without
   reading past the cached index.  Called from hash_traverse like
   overview_verify_groups. */
static void
overview_verify_cached_high(void *data, void *cookie)
{
    struct group *group = data;
    bool *status = cookie;
    void *search;
    unsigned long artnum;
    char *overview;
    int length;
    TOKEN token;
    time_t arrived;

    search = OVopensearch(group->group, group->low, group->high);
    if (search == NULL) {
        warn("Unable to open search for %s", group->group);
        *status = false;
        return;
    }
    while (OVsearch(search, &artnum, &overview, &length, &token, &arrived))
        ;
    OVclosesearch(search);
    if (!OVgetartinfo(group->group, group->high, &token)) {
        warn("Cached lookup of %s:%lu failed", group->group, group->high);
        *status = false;
    }
    if (OVgetartinfo(group->group, group->high + 1, &token)) {
        warn("Found %s:%lu past the high water mark", group->group,
             group->high + 1);
        *status = false;
    }
}

/* Verify that a read-only buffindexed process can remap group.index after a
   writer grows it.  This specifically exercises mmap protection on the rare
   remap path rather than the protection used during initial open. */
static bool
overview_verify_readonly_remap(void)
{
    char flag[] = NF_FLAG_OK_STRING;
    char group[64];
    char target[] = "remap.1024";
    char byte;
    int ready[2], resume[2], result[2];
    int i, low, high, count, seenflag, status;
    pid_t child;
    bool okay = true;

    if (pipe(ready) < 0 || pipe(resume) < 0 || pipe(result) < 0)
        sysdie("Cannot create remap test pipes");
    child = fork();
    if (child < 0)
        sysdie("Cannot fork remap test child");
    /* Bound both sides of the pipe exchange, including waitpid. */
    alarm(60);
    if (child == 0) {
        close(ready[0]);
        close(resume[1]);
        close(result[0]);
        OVclose();
        byte = OVopen(OV_READ) ? 1 : 0;
        if (write(ready[1], &byte, 1) != 1 || byte == 0)
            _exit(1);
        if (read(resume[0], &byte, 1) != 1)
            _exit(1);
        byte = OVgroupstats(target, &low, &high, &count, &seenflag) ? 1 : 0;
        if (write(result[1], &byte, 1) != 1)
            _exit(1);
        OVclose();
        _exit(0);
    }

    close(ready[1]);
    close(resume[0]);
    close(result[1]);
    if (read(ready[0], &byte, 1) != 1 || byte == 0)
        okay = false;
    for (i = 0; i <= 1024; i++) {
        snprintf(group, sizeof(group), "remap.%d", i);
        if (!OVgroupadd(group, 1, 0, flag))
            okay = false;
    }
    byte = 1;
    if (write(resume[1], &byte, 1) != 1)
        okay = false;
    if (read(result[0], &byte, 1) != 1 || byte == 0)
        okay = false;
    close(ready[0]);
    close(resume[1]);
    close(result[0]);
    if (waitpid(child, &status, 0) != child || !WIFEXITED(status)
        || WEXITSTATUS(status) != 0)
        okay = false;
    alarm(0);
    return okay;
}

/* Count descriptors before and after filling the tradindexed cache. */
static int
open_descriptors(int limit)
{
    int fd, count = 0;

    for (fd = 0; fd < limit; fd++)
        if (fcntl(fd, F_GETFD) >= 0)
            count++;
    return count;
}

/* Each cached group holds two files.  Write more groups than the cache
   can hold to check that there is room to open a group before eviction. */
static void
check_cache(int test, int fdlimit, unsigned long configured, int expected)
{
    char group[32];
    char flag[] = NF_FLAG_OK_STRING;
    char line[] = "1\ttest\r\n";
    int before, held, i;
    int limit = getfdlimit();
    bool result;

    /* Allow for group.index and two files per group, including the group
       opened before eviction.  The test may have inherited open files. */
    if (limit - open_descriptors(limit) < 1 + 2 * (expected + 1)) {
        skip(test, "too few free descriptors for this cache size");
        return;
    }
    innconf->overcachesize = configured;
    if (!overview_init(fdlimit))
        die("Opening the overview database failed, cannot continue");
    before = open_descriptors(limit);
    for (i = 0; i < 80; i++) {
        snprintf(group, sizeof(group), "example.group%d", i);
        if (!OVgroupadd(group, 1, 0, flag)
            || OV_ADD(OVTYPE, group, 1, faketoken, line, sizeof(line) - 1, 1,
                      0)
                   != OVADDCOMPLETED)
            break;
    }
    held = open_descriptors(limit) - before;
    result = i == 80 && held == 2 * expected && getfdlimit() == limit
             && innconf->overcachesize == configured;
    if (!result)
        diag("wrote %d groups, kept %d descriptors (expected %d),"
             " process limit %d, overcachesize %lu",
             i, held, 2 * expected, getfdlimit(), innconf->overcachesize);
    OVclose();
    ok(test, result);
}

/* After adding the article number, tab and CRLF, an 8188-byte payload
   fits in a buffindexed block for article 1 but not for article 10. */
#define CROSSPOST_SIZE 8188

/* Exercise both OVadd (innd) and overview_add_xref (overchan).  Each must
   report the rejection and still store the fitting record in either order. */
static bool
check_rejected_crosspost(struct overview *overview, bool rejected_first)
{
    const char *fitting =
        rejected_first ? "example.fit-after" : "example.fit-before";
    const char *rejected =
        rejected_first ? "example.large-first" : "example.large-last";
    const char prefix[] = "\tXref: inn.example.com ";
    char flag[] = NF_FLAG_OK_STRING;
    char data[CROSSPOST_SIZE], xref[256];
    int fitting_count, rejected_count;
    bool result;

    if (!buffindexed_groupadd(fitting, 0, 0, flag)
        || !buffindexed_groupadd(rejected, 0, 0, flag))
        bail("cannot create crosspost groups");
    if (rejected_first)
        snprintf(xref, sizeof(xref), "%s%s:10 %s:1", prefix, rejected,
                 fitting);
    else
        snprintf(xref, sizeof(xref), "%s%s:1 %s:10", prefix, fitting,
                 rejected);
    memset(data, 'x', sizeof(data));
    memcpy(data + sizeof(data) - strlen(xref), xref, strlen(xref));
    if (overview == NULL) {
        result = OVadd(faketoken, data, sizeof(data), 1, 0) == OVADDPARTIAL;
    } else {
        struct overview_data article = {0};

        article.token = faketoken;
        article.arrived = 1;
        article.overview = data;
        article.overlen = sizeof(data);
        result = !overview_add_xref(overview, xref + strlen(prefix), &article);
    }
    if (!buffindexed_groupstats(fitting, NULL, NULL, &fitting_count, NULL)
        || !buffindexed_groupstats(rejected, NULL, NULL, &rejected_count,
                                   NULL))
        bail("cannot get crosspost group counts");
    if (!result || fitting_count != 1 || rejected_count != 0)
        diag("%s: rejection reported %d, %s count %d, %s count %d",
             overview == NULL ? "OVadd" : "overview_add_xref", result, fitting,
             fitting_count, rejected, rejected_count);
    return result && fitting_count == 1 && rejected_count == 0;
}

/* A missing group or an article below the low water mark must count
   as neither a rejection nor a stored record, whichever group fits. */
static bool
check_skipped_group(bool missing)
{
    char group[] = "example.old";
    char current[] = "example.current";
    const char *skipped = missing ? "example.absent" : group;
    char flag[] = NF_FLAG_OK_STRING;
    char data[CROSSPOST_SIZE], xref[128];
    bool cutoff = true;
    TOKEN token;
    OVADDRESULT result;

    if (!OVgroupadd(current, 1, 0, flag))
        bail("cannot create fitting group");
    if (!missing
        && (!OVgroupadd(group, 11, 10, flag) || !OVctl(OVCUTOFFLOW, &cutoff)))
        bail("cannot set up cutoff group");

    /* Only the skipped group fits.  No record was stored. */
    snprintf(xref, sizeof(xref), "\tXref: inn.example.com %s:1 %s:10", skipped,
             current);
    memset(data, 'x', sizeof(data));
    memcpy(data + sizeof(data) - strlen(xref), xref, strlen(xref));
    result = OVadd(faketoken, data, sizeof(data), 1, 0);
    if (result != OVADDREJECTED) {
        diag("OVadd returned %d after skipping %s and rejecting %s",
             (int) result, skipped, current);
        return false;
    }

    /* Only the skipped group is oversized.  Store the other record. */
    snprintf(xref, sizeof(xref), "\tXref: inn.example.com %s:10 %s:%d",
             skipped, current, missing ? 1 : 2);
    memset(data, 'x', sizeof(data));
    memcpy(data + sizeof(data) - strlen(xref), xref, strlen(xref));
    result = OVadd(faketoken, data, sizeof(data), 1, 0);
    return result == OVADDCOMPLETED
           && OVgetartinfo(current, missing ? 1 : 2, &token);
}

/* Make the fitting group's data write fail by temporarily replacing the
   buffer descriptor with a read-only one.  OVadd must report the failure
   even though the first group already rejected this record. */
static bool
check_failed_crosspost(void)
{
    const char xref[] = "\tXref: inn.example.com example.large-first:10"
                        " example.fit-after:2";
    char data[CROSSPOST_SIZE];
    struct stat buffer, st;
    int fd, saved, readonly, limit = getfdlimit();
    OVADDRESULT result;

    if (stat("ov-tmp/buffer", &buffer) < 0)
        sysbail("cannot stat overview buffer");
    for (fd = 0; fd < limit; fd++)
        if (fstat(fd, &st) == 0 && st.st_dev == buffer.st_dev
            && st.st_ino == buffer.st_ino)
            break;
    if (fd == limit)
        bail("cannot find overview buffer descriptor");
    saved = dup(fd);
    readonly = open("ov-tmp/buffer", O_RDONLY);
    if (saved < 0 || readonly < 0 || dup2(readonly, fd) < 0)
        sysbail("cannot replace overview buffer descriptor");
    close(readonly);
    memset(data, 'x', sizeof(data));
    memcpy(data + sizeof(data) - strlen(xref), xref, strlen(xref));
    result = OVadd(faketoken, data, sizeof(data), 1, 0);
    if (dup2(saved, fd) < 0)
        sysbail("cannot restore overview buffer descriptor");
    close(saved);
    return result == OVADDFAILED;
}

/* Write one of the files read by group-based expiry. */
static void
write_file(const char *path, const char *data)
{
    FILE *f = fopen(path, "w");

    if (f == NULL || fputs(data, f) == EOF || fclose(f) == EOF)
        sysbail("cannot write %s", path);
}

/* Store an article in one group. */
static bool
add_article(char *group, ARTNUM artnum)
{
    char line[256];
    TOKEN token;

    snprintf(line, sizeof(line),
             "Test\tuser@example.com\tFri, 01 Feb 2002 15:30:16 -0800\t"
             "<expire%lu@example.com>\t\t100\t5\tXref: inn.example.com "
             "%s:%lu",
             artnum, group, artnum);
    return OVadd(faketoken, line, strlen(line), 1, 0) == OVADDCOMPLETED
           && OVgetartinfo(group, artnum, &token);
}

/* The end of an expiration run purges the articles of the groups it did not
   process, but not those of a group created meanwhile.  Runs two tests. */
static void
check_expire_new_group(int test)
{
    char processed[] = "example.processed";
    char forgotten[] = "example.forgotten";
    char created[] = "example.created";
    char flag[] = NF_FLAG_OK_STRING;
    int count;
    OVGE ovge;
    TOKEN token;

    /* After a failed OVopen, as in the test before, only OVclose lets the
       next OVopen try again. */
    OVclose();
    if (!overview_init(0) || !OVgroupadd(processed, 1, 0, flag)
        || !OVgroupadd(forgotten, 1, 0, flag) || !add_article(forgotten, 1))
        bail("cannot set up the groups to expire");

    /* Never expire the articles themselves, which are not in a spool. */
    write_file("ov-tmp/active", "example.processed 0000000000 0000000001 y\n"
                                "example.forgotten 0000000001 0000000001 y\n"
                                "example.created 0000000001 0000000001 y\n");
    write_file("ov-tmp/expire.ctl", "*:A:never:never:never\n");
    free(innconf->pathetc);
    innconf->pathetc = xstrdup("ov-tmp");
    innconf->extraoverviewadvertised = vector_new();
    innconf->extraoverviewhidden = vector_new();

    /* Times are compared in seconds, so let the run start in a later second
       than the one the groups were created in. */
    sleep(2);
    memset(&ovge, 0, sizeof(ovge));
    ovge.quiet = true;
    ovge.now = time(NULL);
    if (!OVctl(OVGROUPBASEDEXPIRE, &ovge)
        || !OVexpiregroup(processed, NULL, NULL, NULL)
        || !OVgroupadd(created, 1, 0, flag) || !add_article(created, 1)
        || !OVexpiregroup(NULL, NULL, NULL, NULL))
        bail("cannot expire the groups");
    ok(test, OVgroupstats(forgotten, NULL, NULL, &count, NULL) && count == 0);
    ok(test + 1, add_article(created, 2)
                     && OVgroupstats(created, NULL, NULL, &count, NULL)
                     && count == 2 && OVgetartinfo(created, 1, &token));
    OVclose();
    vector_free(innconf->extraoverviewadvertised);
    vector_free(innconf->extraoverviewhidden);
}

int
main(void)
{
    struct hash *groups;
    bool status;
    int fd;
    char trailing = 0;

    test_init(39);

    if (access("../data/overview/basic", F_OK) == 0) {
        if (chdir("../data") < 0) {
            sysbail("cannot chdir to ../data");
        }
    } else if (access("data/overview/basic", F_OK) == 0) {
        if (chdir("data") < 0) {
            sysbail("cannot chdir to data");
        }
    } else if (access("tests/data/overview/basic", F_OK) == 0) {
        if (chdir("tests/data") < 0) {
            sysbail("cannot chdir to tests/data");
        }
    }

    fake_innconf();
    /* Exercise the caller limit with both overview methods. */
    if (!overview_init(128))
        die("Opening the overview database failed, cannot continue");
    ok(1, true);

    groups = overview_load("overview/basic");
    ok(2, true);
    status = true;
    hash_traverse(groups, overview_verify_groups, &status);
    ok(3, status);
    ok(4, overview_verify_data("overview/basic"));
    ok(5, overview_verify_search("overview/basic"));
    hash_free(groups);
    OVclose();
    ok(6, true);

    if (!overview_init(0))
        die("Opening the overview database failed, cannot continue");
    ok(7, true);

    groups = overview_load("overview/reversed");
    ok(8, true);
    status = true;
    hash_traverse(groups, overview_verify_groups, &status);
    ok(9, status);
    ok(10, overview_verify_data("overview/basic"));
    ok(11, overview_verify_search("overview/basic"));
    hash_free(groups);
    OVclose();
    ok(12, true);

    if (!overview_init(0))
        die("Opening the overview database failed, cannot continue");
    ok(13, true);

    groups = overview_load("overview/high-numbered");
    ok(14, true);
    ok(15, overview_verify_data("overview/high-numbered"));
    ok(16, overview_verify_full_search("overview/high-numbered"));
    hash_free(groups);
    OVclose();
    ok(17, true);

    if (!overview_init(0))
        die("Opening the overview database failed, cannot continue");
    ok(18, true);

    groups = overview_load("overview/bogus");
    ok(19, true);
    ok(20, overview_verify_data("overview/bogus"));
    hash_free(groups);
    OVclose();

    if (strcmp(innconf->ovmethod, "buffindexed") == 0) {
        if (!overview_init(0))
            die("Opening the overview database failed, cannot continue");
        status = overview_verify_readonly_remap();
        OVclose();
        ok(21, status);
    } else {
        skip(21, "read-only remap test is buffindexed-specific");
    }

    if (strcmp(innconf->ovmethod, "buffindexed") == 0) {
        bool cache = true;

        if (!overview_init(0))
            die("Opening the overview database failed, cannot continue");
        groups = overview_load("overview/basic");
        status = OVctl(OVCACHEKEEP, &cache);
        hash_traverse(groups, overview_verify_cached_high, &status);
        cache = false;
        OVctl(OVCACHEKEEP, &cache);
        hash_free(groups);
        OVclose();
        ok(22, status);
    } else {
        skip(22, "cached index lookup test is buffindexed-specific");
    }

    if (strcmp(innconf->ovmethod, "buffindexed") == 0) {
        struct overview *overview;

        if (!overview_init(0))
            bail("cannot open buffindexed with OVopen");
        ok(23, check_rejected_crosspost(NULL, true));
        ok(24, check_rejected_crosspost(NULL, false));
        ok(25, check_failed_crosspost());
        ok(26, check_skipped_group(true));
        ok(27, check_skipped_group(false));
        OVclose();

        overview_reset();
        overview = overview_open(OV_READ | OV_WRITE);
        if (overview == NULL)
            bail("cannot open buffindexed with overview_open");
        ok(28, check_rejected_crosspost(overview, true));
        ok(29, check_rejected_crosspost(overview, false));
        overview_close(overview);
    } else {
        skip_block(23, 7, "crosspost size tests are buffindexed-specific");
    }

    if (strcmp(innconf->ovmethod, "buffindexed") == 0) {
        key_t key = ftok("ov-tmp/buffer", 0);

        if (key == (key_t) -1 || key == IPC_PRIVATE)
            bail("cannot get a usable IPC key for ov-tmp/buffer");
        fd = open("ov-tmp/group.index", O_WRONLY | O_APPEND);
        if (fd < 0 || xwrite(fd, &trailing, 1) != 1)
            sysbail("cannot append partial group.index entry");
        close(fd);
        status = OVopen(OV_READ | OV_WRITE);
        ok(30, !status);
        if (status)
            OVclose();
        ok(31, shmget(key, 1, 0) == -1 && errno == ENOENT);
        ok(32, semget(key, 0, 0) == -1 && errno == ENOENT);
    } else {
        skip(30, "partial group.index test is buffindexed-specific");
        skip(31, "shared memory is buffindexed-specific");
        skip(32, "semaphores are buffindexed-specific");
    }

    /* Run last since this lowers the process descriptor limit. */
    if (strcmp(innconf->ovmethod, "tradindexed") != 0) {
        skip_block(33, 4, "descriptor limit tests are tradindexed-specific");
    } else if (getfdlimit() < 128 || setfdlimit(128) < 0
               || getfdlimit() != 128) {
        skip_block(33, 4, "cannot set a limit of 128 descriptors");
    } else {
        check_cache(33, 64, 64, 16);  /* Caller sets a lower limit. */
        check_cache(34, 64, 8, 8);    /* Keep a smaller cache. */
        check_cache(35, 256, 64, 32); /* Process limit wins. */
        check_cache(36, 0, 64, 32);   /* Ordinary OVopen. */
    }

    if (strcmp(innconf->ovmethod, "buffindexed") == 0)
        check_expire_new_group(37);
    else
        skip_block(37, 2, "tradindexed does not purge groups");
    if (system("/bin/rm -rf ov-tmp") < 0)
        sysdie("Cannot rm ov-tmp");
    ok(39, true);

    return 0;
}
