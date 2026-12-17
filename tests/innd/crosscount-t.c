/*
**  Test newsfeeds crosspost limits with large group counts.
*/

#include "portable/system.h"

#include "../../innd/art.c"

#define LIBTEST_NEW_FORMAT 1
#include "tap/basic.h"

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

int
main(void)
{
    innconf = xcalloc(1, sizeof(*innconf));
    Log = fopen("/dev/null", "w");
    if (Log == NULL)
        sysbail("cannot open /dev/null");

    plan(6);

    ok(sent(30, 1, 5), "count below the limit is sent");
    ok(!sent(30, 1, 6), "count above the limit is held back");
    ok(!sent(30, 1, 46341), "signed overflow cannot bypass the limit");
    ok(!sent(30, 1, 65536), "zero low word cannot bypass the limit");
    ok(!sent(INT_MAX, 1, 46341), "large limit still rejects larger count");
    ok(sent(0, 1, 65536), "zero disables the crosspost limit");

    fclose(Log);
    free(innconf);
    return 0;
}
