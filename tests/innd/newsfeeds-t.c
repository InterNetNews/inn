/* Test newsfeeds parsing through ctlinnd begin and checkfile, and the limit
   on open file feeds set through ctlinnd param. */

#include "portable/system.h"

#include "../../innd/cc.c"

#define LIBTEST_NEW_FORMAT 1
#include "tap/basic.h"

static char directory[] = "newsfeeds-XXXXXX";
static char *path;

/* SITEreadfile caches entries by inode, size and modification time.  Use
   a new inode even when the replacement is the same size. */
static void
write_feeds(const char *text)
{
    char *tmp = concatpath(directory, "new");
    FILE *file = fopen(tmp, "w");

    if (file == NULL || fputs(text, file) == EOF || fclose(file) != 0
        || rename(tmp, path) < 0)
        sysbail("cannot write newsfeeds");
    free(tmp);
}

int
main(void)
{
    static const char *const bad[] = {
        "Zq",
        "Az",
        "F",
        "Nz",
        "O",
        "Q1/2_13",
        "Qbad",
        "Q2/1",
        "Tz",
        "Wz",
        "Wnnnnnnnnnnnnnnnnnnnnn",
    };
    char sitename[] = "peer";
    char othername[] = "other";
    char mename[] = "ME";
    char outpath[] = ".";
    char groupname[] = "example.test";
    char *site[] = {sitename, NULL};
    char *other[] = {othername, NULL};
    char *me[] = {mename, NULL};
    char badlimits[][32] = {
        "0",  "-1",    "",           " 1",
        "+1", "12abc", "4294967297", "999999999999999999999999999999",
    };
    char letter[] = "o", one[] = "1", maximum[32];
    char *limit[] = {letter, NULL, NULL};
    struct innconf config = {0};
    NEWSGROUP group = {0};
    char *entry;
    size_t i;

    plan(3 * ARRAY_SIZE(bad) + 2 * ARRAY_SIZE(badlimits) + 33);
    if (mkdtemp(directory) == NULL)
        sysbail("cannot create directory");
    path = concatpath(directory, INN_PATH_NEWSFEEDS);
    config.pathetc = directory;
    config.pathoutgoing = outpath;
    innconf = &config;
    group.Name = groupname;
    Groups = &group;
    nGroups = 1;
    write_feeds("ME:*/!local::\n");
    SITEparsefile(false);

    /* Each failure must leave the slot available for the next begin.
       Exercise every error return in the flag parser with both callers. */
    for (i = 0; i < ARRAY_SIZE(bad); i++) {
        xasprintf(&entry, "peer/skip:*/world:Fbatch,Oa/b,Q1/2,%s:\n", bad[i]);
        write_feeds(entry);
        free(entry);
        is_string("1 Parse error", CCbegin(site), "begin rejects %s", bad[i]);
        if (!ok(nSites == 1 && Sites[0].Name == NULL && Sites[0].Entry == NULL
                    && group.nSites == 0,
                "no site or subscription left after %s", bad[i]))
            bail("cannot reuse the failed site");
        ok(CCcheckfile(NULL) != NULL, "checkfile rejects %s", bad[i]);
    }

    ok(!NeedReplicdata, "an overlong W flag does not enable replication data");

    write_feeds("peer:*:,Tl,Ffirst,,Fsecond,Oone,Otwo/three,WP,:\n");
    ok(CCcheckfile(NULL) == NULL, "checkfile accepts the corrected feed");
    ok(!NeedPath, "checkfile does not enable Path processing");
    if (!ok(CCbegin(site) == NULL, "begin accepts the corrected feed"))
        bail("cannot check the corrected feed");
    ok(nSites == 1 && SITEfind("peer") == Sites, "begin reuses the slot");
    ok(group.nSites == 1 && group.Sites[0] == 0, "subscribed once");
    is_string("./second", Sites[0].SpoolName, "last F flag wins");
    is_string("two", Sites[0].Originator[0], "last O flag wins");
    is_string("three", Sites[0].Originator[1], "second originator retained");
    ok(NeedPath, "begin enables Path processing");

    write_feeds("ME:!*:WHO,Zq:\n");
    is_string("1 Parse error", CCbegin(me), "reject invalid ME");
    ok(NeedPath && !NeedHeaders && !NeedOverview,
       "failed ME replacement preserves existing requirements");
    ok(ME.Distributions != NULL && strcmp(ME.Distributions[0], "!local") == 0,
       "failed begin keeps the old ME distribution list");
    write_feeds("ME/skip:!*/world::\n");
    ok(CCbegin(me) == NULL, "replace ME with an exclusion list");
    ok(ME.Exclusions != NULL && strcmp(ME.Exclusions[0], "skip") == 0,
       "ME has the new exclusion list");
    ok(nSites == 1 && SITEfind("ME") == NULL, "ME is not a feed");

    write_feeds("ME:::\npeer:*:Tl,WP:\nother:*:Tl,WHOGn:\n");
    ok(CCcheckfile(NULL) == NULL, "checkfile accepts both feeds");
    ok(!Sites[0].IsMaster,
       "checkfile does not mark the active feed as a master");
    ok(NeedPath && !NeedStoredGroup,
       "checkfile preserves the active feed's requirements");

    /* The first begin reused the space allocated for ME.  With peer
       active, this failure forces SITEfree to handle a new slot at the
       end of a grown Sites array. */
    write_feeds("other:*:WG,Tc:\n");
    is_string("1 Parse error", CCbegin(other),
              "reject missing channel command");
    ok(nSites == 2 && Sites[1].Name == NULL && Sites[1].Entry == NULL,
       "the new slot is unused after the failed begin");
    ok(NeedPath && !NeedStoredGroup,
       "field 4 error preserves existing requirements");
    write_feeds("other:*:Tl,WHOGn:\n");
    ok(CCbegin(other) == NULL, "start a second feed");
    ok(nSites == 2 && SITEfind("other") == &Sites[1],
       "the second feed reuses the new slot");
    ok(NeedPath && NeedHeaders && NeedOverview && NeedStoredGroup
           && NeedReplicdata,
       "both feeds contribute to the article data required");

    write_feeds("ME/other:*:Zq:\n");
    is_string("1 Parse error", CCbegin(me),
              "reject invalid ME with exclusions");
    ok(ME.Exclusions != NULL && strcmp(ME.Exclusions[0], "skip") == 0,
       "failed begin keeps the old ME exclusion list");

    write_feeds("ME:::\n");
    SITEparsefile(false);
    ok(nSites == 0 && ME.Name != NULL, "reload after failed begin");

    /* Only startup can turn a zero limit into an automatic one. */
    is_int(0, SITEparsefilelimit("0"), "allow zero for innd -o");
    for (i = 0; i < ARRAY_SIZE(badlimits); i++) {
        MaxOutgoing = 5;
        limit[1] = badlimits[i];
        is_string("1 Bad value", CCparam(limit), "reject limit '%s'",
                  limit[1]);
        is_int(5, MaxOutgoing, "limit '%s' leaves the old one", limit[1]);
    }
    limit[1] = one;
    ok(CCparam(limit) == NULL, "accept a limit of one file");
    is_int(1, MaxOutgoing, "new limit is set");
    snprintf(maximum, sizeof(maximum), "%d", INT_MAX);
    limit[1] = maximum;
    ok(CCparam(limit) == NULL, "accept a limit of INT_MAX");
    is_int(INT_MAX, MaxOutgoing, "largest limit is set");

    SITEfree(&ME);
    free(Sites);
    free(group.Sites);
    free(group.Poison);
    unlink(path);
    free(path);
    rmdir(directory);
    return 0;
}
