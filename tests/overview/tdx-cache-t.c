/* Test eviction of open groups from the tradindexed overview cache. */

#define LIBTEST_NEW_FORMAT 1

#include "portable/system.h"

#include <time.h>

#include "tap/basic.h"

#include "../../storage/tradindexed/tdx-private.h"

/*
**  Fill a two-slot cache, optionally look up the first group, then add a
**  third group.  Retain one reference to each group so the cache never
**  frees the test data.  An open search holds an additional reference.
*/
static bool
check_eviction(HASH a, HASH b, bool lookup, bool search)
{
    struct cache *cache = tdx_cache_create(2);
    struct group_data first = {.refcount = 1};
    struct group_data second = {.refcount = 1};
    struct group_data third = {.refcount = 1};
    HASH c = {{3}};
    bool keep = lookup || search;
    bool result;

    tdx_cache_insert(cache, a, &first);
    tdx_cache_insert(cache, b, &second);
    if (lookup)
        tdx_cache_lookup(cache, a);
    if (search)
        first.refcount++;
    tdx_cache_insert(cache, c, &third);
    result = tdx_cache_lookup(cache, a) == (keep ? &first : NULL)
             && tdx_cache_lookup(cache, b) == (keep ? NULL : &second)
             && tdx_cache_lookup(cache, c) == &third;
    tdx_cache_free(cache);
    return result;
}

int
main(void)
{
    HASH a, b;
    bool inserted, looked_up, inserted_rev, looked_up_rev;
    time_t start;

    plan(6);

    /* Use distinct hash buckets on both big- and little-endian systems. */
    memset(&a, 1, sizeof(a));
    memset(&b, 2, sizeof(b));

    /* Exercise both eviction orders within one second.  With timestamps
       the two cases tie and hash traversal chooses the same victim. */
    alarm(10);
    do {
        start = time(NULL);
        inserted = check_eviction(a, b, false, false);
        looked_up = check_eviction(a, b, true, false);
        inserted_rev = check_eviction(b, a, false, false);
        looked_up_rev = check_eviction(b, a, true, false);
    } while (time(NULL) != start);
    alarm(0);
    ok(inserted, "evict the first group inserted");
    ok(looked_up, "keep the first group after a cache hit");
    ok(inserted_rev, "evict the first group inserted, keys reversed");
    ok(looked_up_rev, "keep the first group after a hit, keys reversed");

    ok(check_eviction(a, b, false, true),
       "evict the group without an open search");
    ok(check_eviction(b, a, false, true),
       "keep the group in use with the keys reversed");
    return 0;
}
