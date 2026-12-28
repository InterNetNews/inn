/* Test that a change of the newsgroups leaves the sites and the other groups
   alone, and that the newsgroup gets the sites a reload would give it. */

#include "portable/system.h"

#include "inn/ov.h"

#include "../../innd/cc.c"

#define LIBTEST_NEW_FORMAT 1
#include "tap/basic.h"

/* A value of SITE.pid that is lost when the site is parsed again. */
#define MARK 4711

static char directory[] = "groupchange-XXXXXX";

/* Every pair of these patterns, with each prefix, is given to a site. */
static const char *const patterns[] = {
    "*",     "a.*",   "a.b",     "a.[bc]", "*.c", "?.b.c",
    "a\\.b", "[^a]*", "*.bin.*", "a.b.c",  "b",   "a.?*z",
};
static const char *const prefixes[] = {"", "!", "@"};
static const char *const flags[] = {"", ",Nm", ",Nu"};

/* None of these groups exists when the sites are set up. */
static const char *const names[] = {
    "a",     "b",       "a.b",     "a.c",        "a.b.c", "a.b.cz",
    "z.b.c", "b.bin.x", "a.bin.b", "a.\303\274", "bin",
};

static void
write_file(const char *name, const char *text)
{
    char *new = concatpath(directory, "new");
    char *path = concatpath(directory, name);
    FILE *file = fopen(new, "w");

    if (file == NULL || fputs(text, file) == EOF || fclose(file) != 0
        || rename(new, path) < 0)
        sysbail("cannot write %s", path);
    free(new);
    free(path);
}

/* Write newsfeeds, with ME somewhere in the middle, and extra at the end. */
static void
write_feeds(const char *extra)
{
    struct buffer feeds = {0, 0, 0, NULL};
    size_t i, j, k, l;
    int n = 0;

    for (i = 0; i < ARRAY_SIZE(patterns); i++)
        for (j = 0; j < ARRAY_SIZE(patterns); j++)
            for (k = 0; k < ARRAY_SIZE(prefixes); k++)
                for (l = 0; l < ARRAY_SIZE(prefixes); l++) {
                    if (n == 300)
                        buffer_append_sprintf(&feeds,
                                              "ME:*,!a.c,@*.bin.b,b::\n");
                    buffer_append_sprintf(
                        &feeds, "s%d:%s%s,%s%s:Tl%s:\n", n, prefixes[k],
                        patterns[i], prefixes[l], patterns[j],
                        flags[(i + j + n) % ARRAY_SIZE(flags)]);
                    n++;
                }
    buffer_append(&feeds, extra, strlen(extra) + 1);
    write_file(INN_PATH_NEWSFEEDS, feeds.data);
    free(feeds.data);
}

static bool
listed(const int *list, int count, int site)
{
    while (--count >= 0)
        if (list[count] == site)
            return true;
    return false;
}

/* Return the groups with their target and the sites they feed or poison. */
static char *
subscriptions(void)
{
    struct buffer text = {0, 0, 0, NULL};
    NEWSGROUP *ngp;
    int i;

    for (ngp = Groups; ngp < &Groups[nGroups]; ngp++) {
        buffer_append_sprintf(&text, "%s=%s", ngp->Name,
                              ngp->Alias == NULL ? "" : ngp->Alias->Name);
        for (i = 0; i < nSites; i++)
            buffer_append_sprintf(
                &text, ",%s%s", listed(ngp->Sites, ngp->nSites, i) ? "+" : "",
                listed(ngp->Poison, ngp->nPoison, i) ? "@" : "");
    }
    buffer_append(&text, "", 1);
    return text.data;
}

/* The sites were kept, and a full setup does not change the lists. */
static void
check(const char *what)
{
    char *kept, *full;
    int i;

    for (i = 0; i < nSites; i++)
        if (Sites[i].Name != NULL && Sites[i].pid != MARK)
            break;
    ok(i == nSites, "%s keeps the sites", what);
    kept = subscriptions();
    ICDsetup(true);
    for (i = 0; i < nSites; i++)
        Sites[i].pid = MARK;
    full = subscriptions();
    ok(strcmp(kept, full) == 0, "%s gives the same lists as a reload", what);
    free(kept);
    free(full);
}

/* Run a command with a group name and a status. */
static void
run(const char *(*command)(char *av[]), const char *name, const char *rest)
{
    char *av[] = {xstrdup(name), xstrdup(rest), xstrdup("test")};
    const char *error = command(av);

    ok(error == NULL, "%s %s%s%s", name, rest, error == NULL ? "" : ": ",
       error == NULL ? "" : error);
    free(av[0]);
    free(av[1]);
    free(av[2]);
}

static int
overview_flag(const char *name)
{
    char *group = xstrdup(name);
    int lo, hi, count, flag = 0;

    if (!OVgroupstats(group, &lo, &hi, &count, &flag))
        flag = 0;
    free(group);
    return flag;
}

int
main(void)
{
    struct innconf config = {0};
    char tradindexed[] = "tradindexed";
    char junk[] = "junk";
    char odd[] = "x";
    char group[] = "a.xz";
    char moderated[] = "m";
    char *change[] = {group, moderated, NULL};
    const char *error;
    char *cleanup;
    size_t i;

    plan(ARRAY_SIZE(names) * 6 + 51);
    if (mkdtemp(directory) == NULL)
        sysbail("cannot create directory");
    config.pathetc = directory;
    config.pathdb = directory;
    config.pathoutgoing = directory;
    config.pathoverview = directory;
    config.enableoverview = true;
    config.ovmethod = tradindexed;
    config.tradindexedmmap = true;
    config.overcachesize = 1;
    innconf = &config;
    gettimeofday(&Now, NULL);
    write_file(INN_PATH_ACTIVE, "control 0000000000 0000000001 n\n"
                                "control.cancel 0000000000 0000000001 n\n"
                                "junk 0000000000 0000000001 n\n");
    write_feeds("");
    if (!OVopen(OV_READ | OV_WRITE))
        bail("cannot open overview");
    ICDsetup(true);
    for (i = 0; i < (size_t) nSites; i++)
        Sites[i].pid = MARK;

    /* Overview is told about the new group only:  the flag of another one,
       wrong on purpose, stays as it is. */
    if (!OVgroupadd(junk, 0, 0, odd))
        bail("cannot change the overview flag");
    run(CCnewgroup, "first", "y");
    ok(overview_flag("first") == 'y', "overview has the new group");
    ok(overview_flag("junk") == 'x', "newgroup leaves other groups alone");
    run(CCchgroup, "first", "m");
    ok(overview_flag("first") == 'm', "overview has the new flag");
    ok(overview_flag("junk") == 'x', "changegroup leaves other groups alone");
    run(CCrmgroup, "first", "");
    ok(overview_flag("first") == 0, "the group is gone from overview");
    ok(overview_flag("junk") == 'x', "rmgroup leaves other groups alone");
    check("a new group, changed and removed,");

    /* Create each group, then change what the Nm and Nu flags look at. */
    for (i = 0; i < ARRAY_SIZE(names); i++) {
        run(CCnewgroup, names[i], i % 2 == 0 ? "y" : "m");
        check("newgroup");
        run(CCchgroup, names[i], i % 2 == 0 ? "m" : "y");
        check("changegroup");
    }

    /* The target of an alias appears and goes away. */
    run(CCnewgroup, "alias", "=target");
    ok(NGfind("alias")->Alias == NULL, "an alias without its target");
    run(CCnewgroup, "target", "y");
    ok(NGfind("alias")->Alias == NGfind("target"), "the target appears");
    check("newgroup of a target");
    run(CCrmgroup, "target", "");
    ok(NGfind("alias")->Alias == NULL, "the target goes away");
    check("rmgroup of a target");

    /* First and last group of the active file. */
    run(CCrmgroup, "alias", "");
    check("rmgroup of the last group");
    run(CCrmgroup, "a", "");
    check("rmgroup in the middle");

    /* Several changes while the server is paused. */
    Mode = OMpaused;
    run(CCnewgroup, "a", "m");
    run(CCnewgroup, "a.b.z", "y");
    run(CCrmgroup, "a.b", "");
    Mode = OMrunning;
    check("a change while paused");

    /* An edited newsfeeds and a dropped site wait for begin or reload. */
    write_feeds("added:*,@a.*z:Tl:\n");
    run(CCdrop, "s305", "");
    /* s305 takes only moderated groups (Nm). */
    run(CCnewgroup, "b.c", "m");
    ok(SITEfind("s305") == NULL && SITEfind("added") == NULL,
       "newgroup starts no site");
    ok(!listed(NGfind("b.c")->Sites, NGfind("b.c")->nSites, 305),
       "a dropped site is not on the list of a new group");
    run(CCbegin, "s305", "");
    run(CCbegin, "added", "");
    SITEfind("s305")->pid = MARK;
    SITEfind("added")->pid = MARK;
    run(CCnewgroup, "a.xz", "y");
    ok(listed(NGfind("a.xz")->Poison, NGfind("a.xz")->nPoison, nSites - 1),
       "a site just begun is on the list of a new group");
    check("newgroup after drop and begin");

    /* The change to active succeeds even if overview cannot be updated.
       A retry must still update overview after another group is created. */
    OVclose();
    if (!OVopen(OV_READ))
        bail("cannot reopen overview read-only");
    error = CCchgroup(change);
    ok(error != NULL && *error == '1' && strstr(error, "overview") != NULL,
       "changegroup reports the failure to update overview");
    ok(NGfind(group)->Rest[0] == 'm', "active has the new flag");
    ok(overview_flag(group) == 'y', "overview still has the old flag");
    error = CCchgroup(change);
    ok(error != NULL && *error == '1',
       "retry fails while overview is read-only");
    OVclose();
    if (!OVopen(OV_READ | OV_WRITE))
        bail("cannot reopen overview for writing");
    run(CCnewgroup, "other", "y");
    ok(overview_flag(group) == 'y', "newgroup leaves the failed update alone");
    run(CCchgroup, group, moderated);
    ok(overview_flag(group) == 'm', "retry updates the overview flag");
    is_string("0 Group status unchanged", CCchgroup(change),
              "a successful retry clears the pending update");

    OVclose();
    /* tradindexed also creates per-group files in subdirectories. */
    xasprintf(&cleanup, "/bin/rm -rf '%s'", directory);
    if (system(cleanup) != 0)
        bail("cannot remove test directory");
    free(cleanup);
    return 0;
}
