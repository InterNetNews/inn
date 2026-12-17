/*
**  Cache functions for open overview data files.
**
**  This code maintains a cache of open overview data files to avoid some of
**  the overhead involved in closing and reopening files.  All opens and
**  closes should go through this code, and the hit ratio is tracked to check
**  cache effectiveness.
*/

#include "portable/system.h"

#include "inn/hashtab.h"
#include "inn/libinn.h"
#include "inn/messages.h"
#include "inn/storage.h"
#include "tdx-private.h"

/* Returned to callers as an opaque data type, this struct holds all of the
   information about the cache. */
struct cache {
    struct hash *hashtable;
    unsigned int count;
    unsigned int max;
    unsigned long queries;
    unsigned long hits;
    uint64_t sequence; /* Order of cache hits and insertions. */
};

/* A cache entry, holding a group_data struct and some additional information
   used to do cache lookups and to choose what to drop from the cache. */
struct cache_entry {
    struct group_data *data;
    HASH hash;
    uint64_t lastused;
};


/*
**  The hash function for a cache_entry.  Just return as much of the group
**  hash as can fit in an unsigned long.
*/
static unsigned long
entry_hash(const void *key)
{
    const HASH *hash = key;
    unsigned long bucket;

    memcpy(&bucket, hash, sizeof(bucket));
    return bucket;
}


/*
**  Given a cache_entry, return its key.
*/
static const void *
entry_key(const void *data)
{
    const struct cache_entry *entry = (const struct cache_entry *) data;

    return &entry->hash;
}


/*
**  Check to see if two entries are equal.
*/
static bool
entry_equal(const void *key, const void *data)
{
    const HASH *hash = (const HASH *) key;
    const struct cache_entry *entry = (const struct cache_entry *) data;

    return (memcmp(hash, &entry->hash, sizeof(HASH)) == 0);
}


/*
**  Free a cache entry.
*/
static void
entry_delete(void *data)
{
    struct cache_entry *entry = (struct cache_entry *) data;

    entry->data->refcount--;
    if (entry->data->refcount == 0)
        tdx_data_close(entry->data);
    free(entry);
}


/*
**  Prefer evicting the group with the fewest references.  Among groups
**  with the same reference count, evict the least recently used.
*/
static void
entry_find_oldest(void *data, void *cookie)
{
    struct cache_entry *entry = (struct cache_entry *) data;
    struct cache_entry **oldest = (struct cache_entry **) cookie;

    if (*oldest == NULL || entry->data->refcount < (*oldest)->data->refcount
        || (entry->data->refcount == (*oldest)->data->refcount
            && entry->lastused < (*oldest)->lastused))
        *oldest = entry;
}


/*
**  Create a new cache with the given size.
*/
struct cache *
tdx_cache_create(unsigned int size)
{
    struct cache *cache;

    if (size == 0)
        return NULL;
    cache = xmalloc(sizeof(struct cache));
    cache->count = 0;
    cache->max = size;
    cache->queries = 0;
    cache->hits = 0;
    cache->sequence = 0;
    cache->hashtable = hash_create(size * 4 / 3, entry_hash, entry_key,
                                   entry_equal, entry_delete);
    return cache;
}


/*
**  Look up a particular entry and return it.
*/
struct group_data *
tdx_cache_lookup(struct cache *cache, HASH hash)
{
    struct cache_entry *entry;

    cache->queries++;
    entry = hash_lookup(cache->hashtable, &hash);
    if (entry != NULL) {
        cache->hits++;
        entry->lastused = ++cache->sequence;
    }
    return (entry == NULL) ? NULL : entry->data;
}


/*
**  Insert a new entry, clearing out the oldest entry if the cache is
**  currently full.
*/
void
tdx_cache_insert(struct cache *cache, HASH hash, struct group_data *data)
{
    struct cache_entry *entry;

    if (cache->count == cache->max) {
        struct cache_entry *oldest = NULL;

        hash_traverse(cache->hashtable, entry_find_oldest, &oldest);
        if (oldest == NULL) {
            warn("tradindexed: unable to find oldest cache entry");
            return;
        } else {
            if (!hash_delete(cache->hashtable, &oldest->hash)) {
                warn("tradindexed: cannot delete oldest cache entry");
                return;
            }
        }
        cache->count--;
    }
    entry = xmalloc(sizeof(struct cache_entry));
    entry->data = data;
    entry->hash = hash;
    entry->lastused = ++cache->sequence;
    if (!hash_insert(cache->hashtable, &entry->hash, entry)) {
        warn("tradindexed: duplicate cache entry for %s", HashToText(hash));
        free(entry);
    } else {
        entry->data->refcount++;
        cache->count++;
    }
}


/*
**  Delete an entry from the cache.
*/
void
tdx_cache_delete(struct cache *cache, HASH hash)
{
    if (!hash_delete(cache->hashtable, &hash)) {
        warn("tradindexed: unable to remove cache entry for %s",
             HashToText(hash));
    } else {
        cache->count--;
    }
}


/*
**  Delete the cache and all of the resources that it's holding open.
*/
void
tdx_cache_free(struct cache *cache)
{
    hash_free(cache->hashtable);
    free(cache);
}
