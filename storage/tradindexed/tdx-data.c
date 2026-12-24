/*
**  Overview data file handling for the tradindexed overview method.
**
**  Implements the handling of the .IDX and .DAT files for the tradindexed
**  overview method.  The .IDX files are flat arrays of binary structs
**  specifying the offset in the data file of the overview data for a given
**  article as well as the length of that data and some additional meta-data
**  about that article.  The .DAT files contain all of the overview data for
**  that group in wire format.
**
**  Externally visible functions have a tdx_ prefix; internal functions do
**  not.  (Externally visible unfortunately means everything that needs to be
**  visible outside of this object file, not just interfaces exported to
**  consumers of the overview API.)
**
**  Initial implementation in 2002 by Russ Allbery.
**
**  Various bug fixes, code and documentation improvements since then
**  in 2002, 2003, 2005-2007, 2009-2011, 2014, 2017, 2021, 2026.
*/

#include "portable/system.h"

#include "portable/mmap.h"
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>

#include "inn/fdflag.h"
#include "inn/innconf.h"
#include "inn/libinn.h"
#include "inn/messages.h"
#include "inn/mmap.h"
#include "inn/ov.h"
#include "inn/overview.h"
#include "inn/storage.h"
#include "ovinterface.h"
#include "tdx-private.h"
#include "tdx-structure.h"

/* Returned to callers as an opaque data type, this holds the information
   needed to manage a search in progress. */
struct search {
    ARTNUM limit;
    ARTNUM current;
    struct group_data *data;
};

/* Internal prototypes. */
static char *group_path(const char *group);
static int file_open(const char *base, const char *suffix, bool writable,
                     bool append);
static bool file_open_index(struct group_data *, const char *suffix);
static bool file_open_data(struct group_data *, const char *suffix);
static void *map_file(int fd, off_t length, const char *base,
                      const char *suffix);
static bool map_index(struct group_data *data);
static bool map_data(struct group_data *data);
static void unmap_index(struct group_data *data);
static void unmap_data(struct group_data *data);
static ARTNUM index_base(ARTNUM artnum);


/*
**  Determine the path to the data files for a particular group and return
**  it.  Allocates memory which the caller is responsible for freeing.
*/
static char *
group_path(const char *group)
{
    char *path, *p;
    size_t length;
    const char *gp;

    /* The path of the data files for news.groups is dir/n/g/news.groups.  In
       other words, the first letter of each component becomes a directory.
       The length of the path is therefore the length of the base overview
       directory path, one character for the slash, two characters for the
       first letter and initial slash, two characters for each hierarchical
       level of the group, and then the length of the group name.

       For robustness, we want to handle leading or multiple consecutive
       periods.  We only recognize a new hierarchical level after a string of
       periods (which doesn't end the group name). */
    length = strlen(innconf->pathoverview);
    for (gp = group; *gp != '\0'; gp++)
        if (*gp == '.') {
            if (gp[1] == '.' || gp[0] == '\0')
                continue;
            length += 2;
        }
    length += 1 + 2 + strlen(group) + 1;
    path = xmalloc(length);
    strlcpy(path, innconf->pathoverview, length);
    p = path + strlen(innconf->pathoverview);

    /* Generate the hierarchical directories. */
    if (*group != '.' && *group != '\0') {
        *p++ = '/';
        *p++ = *group;
    }
    for (gp = strchr(group, '.'); gp != NULL; gp = strchr(gp, '.')) {
        gp++;
        if (gp == group + 1)
            continue;
        if (*gp != '\0' && *gp != '.' && *gp != '/') {
            *p++ = '/';
            *p++ = *gp;
        }
    }
    *p++ = '/';

    /* Finally, append the group name to the generated path and then replace
       all slashes with commas.  Commas have the advantage of being clearly
       illegal in newsgroup names because of the syntax of the Newsgroups
       header, but aren't shell metacharacters. */
    strlcpy(p, group, length - (p - path));
    for (; *p != '\0'; p++)
        if (*p == '/')
            *p = ',';
    return path;
}


/*
**  Open a data file for a group.  Takes the base portion of the file, the
**  suffix, a bool saying whether or not the file is being opened for write,
**  and a bool saying whether to open it for append.  Returns the file
**  descriptor.
*/
static int
file_open(const char *base, const char *suffix, bool writable, bool append)
{
    char *file;
    int flags, fd;

    file = concat(base, ".", suffix, (char *) 0);
    flags = writable ? (O_RDWR | O_CREAT) : O_RDONLY;
    if (append)
        flags |= O_APPEND;
    fd = open(file, flags, ARTFILE_MODE);
    if (fd < 0 && writable && errno == ENOENT) {
        char *p = strrchr(file, '/');

        *p = '\0';
        if (!MakeDirectory(file, true)) {
            syswarn("tradindexed: cannot create directory %s", file);
            free(file);
            return -1;
        }
        *p = '/';
        fd = open(file, flags, ARTFILE_MODE);
    }
    if (fd < 0) {
        if (errno != ENOENT)
            syswarn("tradindexed: cannot open %s", file);
        free(file);
        return -1;
    }
    free(file);
    return fd;
}


/*
**  Open the index file for a group.  Takes an optional suffix to use instead
**  of IDX (used primarily for expiring).
*/
static bool
file_open_index(struct group_data *data, const char *suffix)
{
    struct stat st;

    if (suffix == NULL)
        suffix = "IDX";
    if (data->indexfd >= 0)
        close(data->indexfd);
    data->indexfd = file_open(data->path, suffix, data->writable, false);
    if (data->indexfd < 0)
        return false;
    if (fstat(data->indexfd, &st) < 0) {
        syswarn("tradindexed: cannot stat %s.%s", data->path, suffix);
        close(data->indexfd);
        data->indexfd = -1;
        return false;
    }
    data->indexinode = st.st_ino;
    fdflag_close_exec(data->indexfd, true);
    return true;
}


/*
**  Open the data file for a group.  Takes an optional suffix to use instead
**  of DAT (used primarily for expiring).
*/
static bool
file_open_data(struct group_data *data, const char *suffix)
{
    if (suffix == NULL)
        suffix = "DAT";
    if (data->datafd >= 0)
        close(data->datafd);
    data->datafd = file_open(data->path, suffix, data->writable, true);
    if (data->datafd < 0)
        return false;
    fdflag_close_exec(data->datafd, true);
    return true;
}


/*
**  Open a particular group.  Allocates a new struct group_data that should be
**  passed to tdx_data_close() when the caller is done with it.
*/
struct group_data *
tdx_data_new(const char *group, bool writable)
{
    struct group_data *data;

    data = xmalloc(sizeof(struct group_data));
    data->path = group_path(group);
    data->writable = writable;
    data->remapoutoforder = false;
    data->high = 0;
    data->base = 0;
    data->indexfd = -1;
    data->datafd = -1;
    data->index = NULL;
    data->data = NULL;
    data->indexlen = 0;
    data->datalen = 0;
    data->indexinode = 0;
    data->refcount = 0;

    return data;
}


/*
**  A group name can leave room for .IDX and .DAT but not .DAT-BAK.
**  Only the component limit rules out a backup.  If the whole path is
**  too long, another host may have created one via a shorter mount path.
*/
static bool
backup_missing(const char *path)
{
    const char *slash;
    char *dir;
    long limit;

    if (errno != ENAMETOOLONG)
        return errno == ENOENT;
    slash = strrchr(path, '/');
    if (slash == NULL)
        return false;
    dir = xstrndup(path, slash - path);
    limit = pathconf(dir, _PC_NAME_MAX);
    free(dir);
    errno = ENAMETOOLONG;
    return limit > 0 && strlen(slash + 1) > (size_t) limit;
}


/*
**  An interrupted install may leave DAT missing or the new DAT beside the
**  old IDX.  Distinguish a missing file from a failed lookup so a new
**  rebuild cannot discard files that repair may still need.
*/
enum rebuild_state {
    REBUILD_CLEAR,
    REBUILD_PENDING,
    REBUILD_ERROR
};

static enum rebuild_state
data_rebuild_state(const char *path)
{
    struct stat st;
    char *file;
    enum rebuild_state state = REBUILD_ERROR;

    file = concat(path, ".DAT-BAK", (char *) 0);
    if (stat(file, &st) < 0) {
        if (backup_missing(file))
            state = REBUILD_CLEAR;
        goto done;
    }
    free(file);
    file = concat(path, ".DAT", (char *) 0);
    if (stat(file, &st) < 0) {
        if (errno == ENOENT)
            state = REBUILD_PENDING;
        goto done;
    }
    free(file);
    file = concat(path, ".IDX-NEW", (char *) 0);
    if (stat(file, &st) == 0)
        state = REBUILD_PENDING;
    else if (errno == ENOENT)
        state = REBUILD_CLEAR;

done:
    if (state == REBUILD_ERROR)
        syswarn("tradindexed: cannot stat %s", file);
    free(file);
    return state;
}


/* Check under the group lock before opening or replacing the files. */
static bool
data_rebuild_ready(const char *path)
{
    enum rebuild_state state = data_rebuild_state(path);

    if (state == REBUILD_PENDING)
        warn("tradindexed: rebuild of %s is incomplete, run tdx-util -F",
             path);
    return state == REBUILD_CLEAR;
}


/*
**  Open the index and data files for a group.  Skip the interrupted rebuild
**  check only for a mapped reader's unlocked attempt, which validates the
**  inode before accepting the files and retries under the lock on a mismatch.
*/
bool
tdx_data_open_files(struct group_data *data, bool check_rebuild)
{
    unmap_index(data);
    unmap_data(data);
    data->index = NULL;
    data->data = NULL;
    if (!file_open_index(data, NULL))
        goto fail;
    if (check_rebuild && !data_rebuild_ready(data->path))
        goto fail;
    if (!file_open_data(data, NULL))
        goto fail;
    return true;

fail:
    if (data->indexfd >= 0) {
        close(data->indexfd);
        data->indexfd = -1;
    }
    if (data->datafd >= 0) {
        close(data->datafd);
        data->datafd = -1;
    }
    return false;
}


/*
**  Map a data file (either index or data), or read in all of the data in the
**  file if we're avoiding mmap.  Takes the base and suffix of the file for
**  error reporting.
*/
static void *
map_file(int fd, off_t length, const char *base, const char *suffix)
{
    char *data;
    size_t size;

    if (length < 0 || (uintmax_t) length > SIZE_MAX) {
        errno = EOVERFLOW;
        syswarn("tradindexed: %s.%s is too large", base, suffix);
        return NULL;
    }
    if (length == 0)
        return NULL;
    size = (size_t) length;

    if (!innconf->tradindexedmmap) {
        data = xmalloc(size);
        if (lseek(fd, 0, SEEK_SET) < 0 || xread(fd, data, length) < 0) {
            syswarn("tradindexed: cannot read data file %s.%s", base, suffix);
            free(data);
            return NULL;
        }
    } else {
        data = mmap(NULL, size, PROT_READ, MAP_SHARED, fd, 0);
        if (data == MAP_FAILED) {
            syswarn("tradindexed: cannot mmap %s.%s", base, suffix);
            return NULL;
        }
    }
    return data;
}


/*
**  Memory map the index file.
*/
static bool
map_index(struct group_data *data)
{
    struct stat st;
    int r;

    r = fstat(data->indexfd, &st);
    if (r == -1) {
        if (errno == ESTALE) {
            if (!file_open_index(data, NULL))
                return false;
            r = fstat(data->indexfd, &st);
            if (r == -1)
                syswarn("tradindexed: cannot stat reopened %s.IDX",
                        data->path);
        } else {
            syswarn("tradindexed: cannot stat %s.IDX", data->path);
        }
    }
    if (r == -1)
        return false;
    data->indexlen = st.st_size;
    data->index = map_file(data->indexfd, data->indexlen, data->path, "IDX");
    return data->index != NULL || data->indexlen == 0;
}


/*
**  Memory map the data file.
*/
static bool
map_data(struct group_data *data)
{
    struct stat st;
    int r;

    r = fstat(data->datafd, &st);
    if (r == -1) {
        if (errno == ESTALE) {
            if (!file_open_data(data, NULL))
                return false;
            r = fstat(data->datafd, &st);
            if (r == -1)
                syswarn("tradindexed: cannot stat reopened %s.DAT",
                        data->path);
        } else {
            syswarn("tradindexed: cannot stat %s.DAT", data->path);
        }
    }
    if (r == -1)
        return false;
    data->datalen = st.st_size;
    data->data = map_file(data->datafd, data->datalen, data->path, "DAT");
    return data->data != NULL || data->datalen == 0;
}


/*
**  Unmap a data file or free the memory copy if we're not using mmap.  Takes
**  the memory to free or unmap, the length for munmap, and the name base and
**  suffix for error reporting.
*/
static void
unmap_file(void *data, off_t length, const char *base, const char *suffix)
{
    if (data == NULL)
        return;
    if (!innconf->tradindexedmmap)
        free(data);
    else {
        if (munmap(data, (size_t) length) < 0)
            syswarn("tradindexed: cannot munmap %s.%s", base, suffix);
    }
    return;
}

/*
**  Unmap the index file.
*/
static void
unmap_index(struct group_data *data)
{
    unmap_file(data->index, data->indexlen, data->path, "IDX");
    data->index = NULL;
}


/*
**  Unmap the data file.
*/
static void
unmap_data(struct group_data *data)
{
    unmap_file(data->data, data->datalen, data->path, "DAT");
    data->data = NULL;
}

/*
**  Determine if the file handle associated with the index table is stale
*/
static bool
stale_index(struct group_data *data)
{
    struct stat st;
    int r;

    r = fstat(data->indexfd, &st);
    return r == -1 && errno == ESTALE;
}


/*
**  Determine if the file handle associated with the data table is stale
*/
static bool
stale_data(struct group_data *data)
{
    struct stat st;
    int r;

    r = fstat(data->datafd, &st);
    return r == -1 && errno == ESTALE;
}


/*
**  Retrieves the article metainformation stored in the index table (all the
**  stuff we can return without opening the data file).  Takes the article
**  number and returns a pointer to the index entry.  Also takes the high
**  water mark from the group index; this is used to decide whether to attempt
**  remapping of the index file if the current high water mark is too low.
*/
const struct index_entry *
tdx_article_entry(struct group_data *data, ARTNUM article, ARTNUM high)
{
    struct index_entry *entry;
    ARTNUM offset;

    if (article > data->high && high > data->high) {
        unmap_index(data);
        map_index(data);
        data->high = high;
        /* Mark the data file to be remapped for the next opensearch. */
        data->remapoutoforder = true;
    } else if (innconf->nfsreader && stale_index(data))
        unmap_index(data);
    if (data->index == NULL)
        if (!map_index(data))
            return NULL;

    if (article < data->base)
        return NULL;
    offset = article - data->base;
    if (offset >= data->indexlen / sizeof(struct index_entry))
        return NULL;
    entry = data->index + offset;
    if (entry->length == 0)
        return NULL;
    return entry;
}


/*
**  Begin an overview search.  In addition to the bounds of the search, we
**  also take the high water mark from the group index; this is used to decide
**  whether or not to attempt remapping of the index file if the current high
**  water mark is too low.
*/
struct search *
tdx_search_open(struct group_data *data, ARTNUM start, ARTNUM end, ARTNUM high)
{
    struct search *search;

    if (end < data->base)
        return NULL;
    if (end < start)
        return NULL;

    if ((end > data->high && high > data->high) || data->remapoutoforder) {
        data->remapoutoforder = false;
        unmap_data(data);
        unmap_index(data);
        map_index(data);
        data->high = high;
    }

    if (start > data->high)
        return NULL;

    if (innconf->nfsreader && stale_index(data))
        unmap_index(data);
    if (data->index == NULL)
        if (!map_index(data))
            return NULL;
    if (innconf->nfsreader && stale_data(data))
        unmap_data(data);
    if (data->data == NULL)
        if (!map_data(data))
            return NULL;

    search = xmalloc(sizeof(struct search));
    search->limit = end - data->base;
    search->current = (start < data->base) ? 0 : start - data->base;
    search->data = data;
    search->data->refcount++;

    return search;
}


/*
**  Return the next record in a search.
*/
bool
tdx_search(struct search *search, struct article *artdata)
{
    struct index_entry *entry;
    size_t count, max;

    if (search == NULL || search->data == NULL)
        return false;
    if (search->data->index == NULL || search->data->data == NULL)
        return false;

    count = search->data->indexlen / sizeof(struct index_entry);
    if (search->current >= count)
        return false;
    max = count - 1;
    entry = search->data->index + search->current;
    while (search->current <= search->limit && search->current <= max) {
        if (entry->length != 0)
            break;
        search->current++;
        entry++;
    }
    if (search->current > search->limit || search->current > max)
        return false;

    /* There is a small chance that remapping the data file could make this
       offset accessible, but changing the memory location in the middle of
       a search conflicts with what we return for OVSTATICSEARCH.  And it
       seems not to be an issue in limited testing, although write caching
       that leads to on-disk IDX and DAT being out of sync could trigger a
       problem here. */
    if (entry->offset < 0 || entry->length < 0
        || entry->offset > search->data->datalen
        || (off_t) entry->length > search->data->datalen - entry->offset) {
        search->data->remapoutoforder = true;
        warn("Invalid or inaccessible entry for article %lu in %s.IDX:"
             " offset %lu length %lu datalength %lu",
             search->current + search->data->base, search->data->path,
             (unsigned long) entry->offset, (unsigned long) entry->length,
             (unsigned long) search->data->datalen);
        return false;
    }

    artdata->number = search->current + search->data->base;
    artdata->overview = search->data->data + entry->offset;
    artdata->overlen = entry->length;
    artdata->token = entry->token;
    artdata->arrived = entry->arrived;
    artdata->expires = entry->expires;

    search->current++;
    return true;
}


/*
**  End an overview search.
*/
void
tdx_search_close(struct search *search)
{
    if (search->data != NULL) {
        search->data->refcount--;
        if (search->data->refcount == 0)
            tdx_data_close(search->data);
    }
    free(search);
}


/*
**  Given an article number, return an index base appropriate for that article
**  number.  This includes a degree of slop so that we don't have to
**  constantly repack if the article numbers are clustered around a particular
**  value but don't come in order.
*/
static ARTNUM
index_base(ARTNUM artnum)
{
    return (artnum > 128) ? (artnum - 128) : 1;
}


/*
**  Store the data for a single article into the overview files for a group.
**  Assumes any necessary repacking has already been done.  If the base value
**  in the group_data structure is 0, assumes this is the first time we've
**  written overview information to this group and sets it appropriately.
*/
bool
tdx_data_store(struct group_data *data, const struct article *article)
{
    struct index_entry entry;
    off_t offset;

    if (!data->writable)
        return false;
    if (data->base == 0)
        data->base = index_base(article->number);
    if (data->base > article->number) {
        warn("tradindexed: cannot add %lu to %s.IDX, base == %lu",
             article->number, data->path, data->base);
        return false;
    }

    /* Write out the data and fill in the index entry. */
    memset(&entry, 0, sizeof(entry));
    if (xwrite(data->datafd, article->overview, article->overlen) < 0) {
        syswarn("tradindexed: cannot append %lu of data for %lu to %s.DAT",
                (unsigned long) article->overlen, article->number, data->path);
        return false;
    }
    entry.offset = lseek(data->datafd, 0, SEEK_CUR);
    if (entry.offset < 0) {
        syswarn("tradindexed: cannot get offset for article %lu in %s.DAT",
                article->number, data->path);
        return false;
    }
    entry.length = article->overlen;
    entry.offset -= entry.length;
    entry.arrived = article->arrived;
    entry.expires = article->expires;
    entry.token = article->token;

    /* Write out the index entry. */
    offset = (article->number - data->base) * sizeof(struct index_entry);
    if (xpwrite(data->indexfd, &entry, sizeof(entry), offset) < 0) {
        syswarn("tradindexed: cannot write index record for %lu in %s.IDX",
                article->number, data->path);
        return false;
    }
    return true;
}


/*
**  Cancels a particular article by removing its index entry.  The data will
**  still be present in the data file until the next expire run, but it won't
**  be returned by searches.
*/
bool
tdx_data_cancel(struct group_data *data, ARTNUM artnum)
{
    static const struct index_entry empty;
    off_t offset;

    if (!data->writable)
        return false;
    if (data->base == 0 || artnum < data->base || artnum > data->high)
        return false;
    offset = (artnum - data->base) * sizeof(struct index_entry);
    if (xpwrite(data->indexfd, &empty, sizeof(empty), offset) < 0) {
        syswarn("tradindexed: cannot cancel index record for %lu in %s.IDX",
                artnum, data->path);
        return false;
    }
    return true;
}


/*
**  Start the process of packing a group (rewriting its index file so that it
**  uses a different article base).  Takes the article number of an article
**  that needs to be written to the index file and is below the current base.
**  Returns true on success and false on failure, and sets data->base to the
**  new article base and data->indexinode to the new inode number.  At the
**  conclusion of this routine, the new index file has been created, but it
**  has not yet been moved into place; that is done by tdx_data_pack_finish.
*/
bool
tdx_data_pack_start(struct group_data *data, ARTNUM artnum)
{
    ARTNUM base;
    unsigned long delta;
    int fd;
    char *idxfile;
    struct stat st;

    if (!data->writable)
        return false;
    if (data->base <= artnum) {
        warn("tradindexed: tdx_data_pack_start called unnecessarily");
        return false;
    }

    /* Open the new index file. */
    base = index_base(artnum);
    delta = data->base - base;
    fd = file_open(data->path, "IDX-NEW", true, false);
    if (fd < 0)
        return false;
    if (ftruncate(fd, 0) < 0) {
        syswarn("tradindexed: cannot truncate %s.IDX-NEW", data->path);
        goto fail;
    }
    if (fstat(fd, &st) < 0) {
        warn("tradindexed: cannot stat %s.IDX-NEW", data->path);
        goto fail;
    }

    /* For convenience, memory map the old index file. */
    unmap_index(data);
    if (!map_index(data))
        goto fail;

    /* Write the contents of the old index file to the new index file. */
    if (lseek(fd, delta * sizeof(struct index_entry), SEEK_SET) < 0) {
        syswarn("tradindexed: cannot seek in %s.IDX-NEW", data->path);
        goto fail;
    }
    if (xwrite(fd, data->index, data->indexlen) < 0) {
        syswarn("tradindexed: cannot write to %s.IDX-NEW", data->path);
        goto fail;
    }
    if (close(fd) < 0) {
        fd = -1;
        syswarn("tradindexed: cannot close %s.IDX-NEW", data->path);
        goto fail;
    }
    fd = -1;
    data->base = base;
    data->indexinode = st.st_ino;
    return true;

fail:
    if (fd >= 0)
        close(fd);
    idxfile = concat(data->path, ".IDX-NEW", (char *) 0);
    if (unlink(idxfile) < 0)
        syswarn("tradindexed: cannot unlink %s", idxfile);
    free(idxfile);
    return false;
}


/*
**  Finish the process of packing a group by replacing the old index with the
**  new index.  Also reopen the index file and update indexinode to keep our
**  caller from having to close and reopen the index file themselves.
**  Returns false only if the new index was not installed; if reopening it
**  fails, the index descriptor is left closed.
*/
bool
tdx_data_pack_finish(struct group_data *data)
{
    char *newidx, *idx;

    if (!data->writable)
        return false;
    newidx = concat(data->path, ".IDX-NEW", (char *) 0);
    idx = concat(data->path, ".IDX", (char *) 0);
    if (rename(newidx, idx) < 0) {
        syswarn("tradindexed: cannot rename %s to %s", newidx, idx);
        unlink(newidx);
        free(newidx);
        free(idx);
        return false;
    } else {
        free(newidx);
        free(idx);
        file_open_index(data, NULL);
        return true;
    }
}


/*
**  Open the temporary files for a rebuild under the group write lock.
**  A previous rebuild may still need those names for tdx-util -F.  Check
**  before deleting either file, including on the failure path.
*/
struct group_data *
tdx_data_rebuild_start(const char *group)
{
    struct group_data *data;

    data = tdx_data_new(group, true);
    if (!data_rebuild_ready(data->path)) {
        tdx_data_close(data);
        return NULL;
    }
    tdx_data_delete(group, "-NEW");
    if (!file_open_index(data, "IDX-NEW"))
        goto fail;
    if (!file_open_data(data, "DAT-NEW"))
        goto fail;
    return data;

fail:
    tdx_data_delete(group, "-NEW");
    tdx_data_close(data);
    return NULL;
}


/*
**  Finish a rebuild by renaming the new index and data files to their
**  permanent names.
*/
bool
tdx_data_rebuild_finish(const char *group, bool *restored)
{
    char *base, *newidx, *idx, *newdat, *bakdat, *dat;
    bool installed = false;
    bool saved = false;

    *restored = true;
    base = group_path(group);
    idx = concat(base, ".IDX", (char *) 0);
    newidx = concat(base, ".IDX-NEW", (char *) 0);
    dat = concat(base, ".DAT", (char *) 0);
    newdat = concat(base, ".DAT-NEW", (char *) 0);
    bakdat = concat(base, ".DAT-BAK", (char *) 0);
    free(base);

    /* The index is the commit point for a rebuild.  Install the new data
       first, keeping the old data aside until the new index is in place. */
    if (rename(dat, bakdat) == 0)
        saved = true;
    else if (errno != ENOENT) {
        syswarn("tradindexed: cannot back up %s as %s", dat, bakdat);
        goto fail;
    }
    if (rename(newdat, dat) < 0) {
        syswarn("tradindexed: cannot rename %s to %s", newdat, dat);
        goto fail;
    }
    installed = true;
    if (rename(newidx, idx) < 0) {
        syswarn("tradindexed: cannot rename %s to %s", newidx, idx);
        goto fail;
    }
    if (saved && unlink(bakdat) < 0)
        syswarn("tradindexed: cannot remove backup %s", bakdat);
    free(idx);
    free(newidx);
    free(dat);
    free(newdat);
    free(bakdat);
    return true;

fail:
    if (saved && rename(bakdat, dat) < 0) {
        syswarn("tradindexed: cannot restore old data for %s", dat);
        *restored = false;
    } else if (!saved && installed && unlink(dat) < 0) {
        syswarn("tradindexed: cannot remove installed data %s", dat);
        *restored = false;
    }
    free(idx);
    free(newidx);
    free(dat);
    free(newdat);
    free(bakdat);
    return false;
}


/*
**  Do the main work of expiring a group.  Step through each article in the
**  group, only writing the unexpired entries out to the new group.  There's
**  probably some room for optimization here for newsgroups that don't expire
**  so that the files don't have to be rewritten, or newsgroups where all the
**  data at the end of the file is still good and just needs to be moved
**  as-is.
*/
bool
tdx_data_expire_start(const char *group, struct group_data *data,
                      struct group_entry *index,
                      const struct overview_lookup *lookup)
{
    struct group_data *new_data;
    struct search *search = NULL;
    struct article article;
    ARTNUM high;

    new_data = tdx_data_rebuild_start(group);
    if (new_data == NULL)
        return false;
    index->indexinode = new_data->indexinode;

    /* Try to make sure that the search range is okay for even an empty group
       so that we can treat all errors on opening a search as errors. */
    high = index->high > 0 ? index->high : data->base;
    new_data->high = high;
    data->refcount++;
    search = tdx_search_open(data, data->base, high, high);
    if (search == NULL) {
        data->refcount--;
        goto fail;
    }

    /* Loop through all of the articles in the group, adding the ones that are
       still valid to the new index. */
    while (tdx_search(search, &article)) {
        if (!OVarticleexists(lookup, article.token, article.overview,
                             article.overlen))
            continue;
        if (innconf->groupbaseexpiry)
            if (OVgroupbasedexpire(article.token, group, article.overview,
                                   article.overlen, 0, article.arrived,
                                   article.expires))
                continue;
        if (!tdx_data_store(new_data, &article))
            goto fail;
        if (index->base == 0) {
            index->base = new_data->base;
            index->low = article.number;
        }
        if (article.number > index->high)
            index->high = article.number;
        index->count++;
    }

    /* Keep the old group if its removal paths could not be written. */
    if (!OVEXPflush())
        goto fail;

    /* Done; the rest happens in tdx_data_rebuild_finish. */
    tdx_search_close(search);
    data->refcount--;
    tdx_data_close(new_data);
    return true;

fail:
    if (search != NULL) {
        tdx_search_close(search);
        data->refcount--;
    }
    tdx_data_delete(group, "-NEW");
    tdx_data_close(new_data);
    return false;
}


/*
**  Close the data files for a group and free the data structure.
*/
void
tdx_data_close(struct group_data *data)
{
    unmap_index(data);
    unmap_data(data);
    if (data->indexfd >= 0)
        close(data->indexfd);
    if (data->datafd >= 0)
        close(data->datafd);
    free(data->path);
    free(data);
}


/*
**  Delete the data files for a particular group, called when that group is
**  deleted from the server.  Takes an optional suffix, which if present is
**  appended to the ends of the file names (used by expire to delete the -NEW
**  versions of the files).
*/
void
tdx_data_delete(const char *group, const char *suffix)
{
    char *path, *idx, *dat;

    path = group_path(group);
    idx = concat(path, ".IDX", suffix, (char *) 0);
    dat = concat(path, ".DAT", suffix, (char *) 0);
    if (unlink(idx) < 0 && errno != ENOENT)
        syswarn("tradindexed: cannot unlink %s", idx);
    if (unlink(dat) < 0 && errno != ENOENT)
        syswarn("tradindexed: cannot unlink %s", dat);
    if (suffix == NULL) {
        char *backup = concat(path, ".DAT-BAK", (char *) 0);

        if (unlink(backup) < 0 && !backup_missing(backup))
            syswarn("tradindexed: cannot unlink %s", backup);
        free(backup);
    }
    free(dat);
    free(idx);
    free(path);
}


/*
**  RECOVERY AND AUDITING
**
**  All code below this point is not used in the normal operations of the
**  overview method.  Instead, it's code to dump various data structures or
**  audit them for consistency, used by recovery tools and inspection tools.
*/

/*
**  Dump the index file for a given group in human-readable format.
*/
void
tdx_data_index_dump(struct group_data *data, FILE *output)
{
    ARTNUM current;
    struct index_entry *entry, *end;

    if (data->index == NULL)
        if (!map_index(data))
            return;

    current = data->base;
    end = data->index + (data->indexlen / sizeof(struct index_entry));
    for (entry = data->index; entry < end; entry++) {
        fprintf(output, "%lu %lu %lu %lu %lu %s\n", current,
                (unsigned long) entry->offset, (unsigned long) entry->length,
                (unsigned long) entry->arrived, (unsigned long) entry->expires,
                TokenToText(entry->token));
        current++;
    }
}


/* Check a record before installing a rebuilt index or counting it. */
static bool
entry_valid(const struct group_data *data, const struct index_entry *entry,
            const char *group, ARTNUM article)
{
    if (entry->length < 0) {
        warn("tradindexed: negative length %d in %s:%lu", entry->length, group,
             article);
        return false;
    }
    if (entry->offset < 0 || entry->offset > data->datalen
        || (off_t) entry->length > data->datalen) {
        warn("tradindexed: offset %lu or length %lu out of bounds for %s:%lu",
             (unsigned long) entry->offset, (unsigned long) entry->length,
             group, article);
        return false;
    }
    if ((off_t) entry->length > data->datalen - entry->offset) {
        warn("tradindexed: offset %lu plus length %lu out of bounds for"
             " %s:%lu",
             (unsigned long) entry->offset, (unsigned long) entry->length,
             group, article);
        return false;
    }
    if (!overview_check(data->data + entry->offset, entry->length, article)) {
        warn("tradindexed: malformed overview data for %s:%lu", group,
             article);
        return false;
    }
    return true;
}


/* Clear an invalid record on disk. */
static bool
entry_clear(const struct group_data *data, const struct index_entry *entry,
            const char *group, ARTNUM article)
{
    struct index_entry new_entry = *entry;
    off_t offset;

    new_entry.offset = 0;
    new_entry.length = 0;
    offset = (entry - data->index) * sizeof(struct index_entry);
    if (xpwrite(data->indexfd, &new_entry, sizeof(new_entry), offset) < 0) {
        syswarn("tradindexed: unable to repair %s:%lu", group, article);
        return false;
    }
    return true;
}


/*
**  Finish an interrupted rebuild whose published inode identifies IDX-NEW.
**  The group write lock protects these names from other rebuilds throughout
**  validation and installation.  The overview directory is writable only by
**  the news account and trusted administrators.  Validate the staged pair
**  before moving either file.  On failure, retain the published inode and
**  backup so another repair can retry either rename.
*/
static bool
data_recover_rebuild(const char *group, struct group_entry *index)
{
    struct group_data *data;
    struct stat st;
    char *idx, *newidx, *dat, *newdat, *backup;
    unsigned long entries, current;
    bool status = false;
    bool staged_data;

    data = tdx_data_new(group, false);
    idx = concat(data->path, ".IDX", (char *) 0);
    newidx = concat(data->path, ".IDX-NEW", (char *) 0);
    dat = concat(data->path, ".DAT", (char *) 0);
    newdat = concat(data->path, ".DAT-NEW", (char *) 0);
    backup = concat(data->path, ".DAT-BAK", (char *) 0);

    if (stat(backup, &st) < 0) {
        status = backup_missing(backup);
        goto done;
    }
    if (stat(newidx, &st) < 0) {
        status = errno == ENOENT;
        goto done;
    }
    if (!file_open_index(data, "IDX-NEW"))
        goto done;
    if (data->indexinode != index->indexinode) {
        warn("tradindexed: cannot identify rebuilt index for %s", group);
        goto done;
    }
    staged_data = stat(newdat, &st) == 0;
    if (!staged_data && errno != ENOENT)
        goto done;
    if (!file_open_data(data, staged_data ? "DAT-NEW" : "DAT")
        || !map_index(data) || !map_data(data))
        goto done;
    entries = data->indexlen / sizeof(struct index_entry);
    if (data->indexlen % sizeof(struct index_entry) != 0)
        goto done;
    for (current = 0; current < entries; current++) {
        struct index_entry *entry = &data->index[current];

        if (entry->length != 0
            && !entry_valid(data, entry, group, index->base + current))
            goto done;
    }

    /* DAT may already have been installed by an earlier interrupted repair
       or rebuild.  Until IDX is installed, open_files refuses the group. */
    if (staged_data && rename(newdat, dat) < 0) {
        syswarn("tradindexed: cannot install rebuilt data for %s", group);
        goto done;
    }
    if (rename(newidx, idx) < 0) {
        syswarn("tradindexed: cannot install rebuilt index for %s", group);
        goto done;
    }
    if (unlink(backup) < 0 && !backup_missing(backup))
        syswarn("tradindexed: cannot remove backup %s", backup);
    status = true;

done:
    if (!status)
        warn(
            "tradindexed: cannot complete rebuild of %s, saved files retained",
            group);
    free(backup);
    free(newdat);
    free(dat);
    free(newidx);
    free(idx);
    tdx_data_close(data);
    return status;
}


/*
**  Audit the data for a particular group.  Takes the index entry from the
**  group.index file and optionally corrects any problems with the data or the
**  index entry based on the contents of the data.
*/
void
tdx_data_audit(const char *group, struct group_entry *index, bool fix)
{
    struct group_data *data;
    struct index_entry *entry;
    long count;
    off_t expected;
    unsigned long entries, current;
    ARTNUM low = 0, high = 0;
    enum rebuild_state state;
    bool changed = false;
    bool fix_inode = false;
    bool failed = false;

    if (fix && index->indexinode != TDX_REPAIR_INODE
        && !data_recover_rebuild(group, index))
        return;
    data = tdx_data_new(group, true);
    /* An interrupted rebuild can leave the old DAT in DAT-BAK, and so can a
       rollback that failed to restore it.  Restore it before auditing.
       After a failed rollback without a backup, validate the files that
       remain.  Mark the group first: the restored DAT pairs with the old
       IDX, so the group must stay refused until the audit below succeeds. */
    state = data_rebuild_state(data->path);
    if (state == REBUILD_ERROR)
        goto end;
    if (index->indexinode == TDX_REPAIR_INODE || state == REBUILD_PENDING) {
        char *backup = concat(data->path, ".DAT-BAK", (char *) 0);
        char *dat = concat(data->path, ".DAT", (char *) 0);
        bool restored;

        if (fix) {
            index->indexinode = TDX_REPAIR_INODE;
            inn_msync_page(index, sizeof(*index), MS_ASYNC);
            restored = rename(backup, dat) == 0 || backup_missing(backup);
        } else
            restored = access(backup, F_OK) < 0 && backup_missing(backup);

        if (!restored)
            warn("tradindexed: restore %s before repairing %s", backup, group);
        free(backup);
        free(dat);
        if (!restored) {
            tdx_data_close(data);
            return;
        }
    }
    if (!tdx_data_open_files(data, true)) {
        tdx_data_close(data);
        return;
    }
    if (!map_index(data))
        goto end;
    if (!map_data(data))
        goto end;

    /* Check the inode of the index.  Readers trust files whose inode
       matches, so record the correction only once every other correction
       has been written. */
    if (data->indexinode != index->indexinode) {
        warn("tradindexed: index inode mismatch for %s: %lu != %lu", group,
             (unsigned long) data->indexinode,
             (unsigned long) index->indexinode);
        fix_inode = fix;
    }

    /* Check the index size. */
    entries = data->indexlen / sizeof(struct index_entry);
    expected = entries * sizeof(struct index_entry);
    if (data->indexlen != expected) {
        warn("tradindexed: %lu bytes of trailing trash in %s.IDX",
             (unsigned long) (data->indexlen - expected), data->path);
        if (fix) {
            unmap_index(data);
            if (ftruncate(data->indexfd, expected) < 0) {
                syswarn("tradindexed: cannot truncate %s.IDX", data->path);
                failed = true;
            }
            if (!map_index(data))
                goto end;
        }
    }

    /* Count only valid records.  With tradindexedmmap disabled, clearing a
       bad record on disk does not update the copy we are scanning. */
    for (current = 0, count = 0; current < entries; current++) {
        ARTNUM article = index->base + current;

        entry = &data->index[current];
        if (entry->length == 0)
            continue;
        if (!entry_valid(data, entry, group, article)) {
            if (fix && !entry_clear(data, entry, group, article))
                failed = true;
            continue;
        }
        if (low == 0)
            low = article;
        high = article;
        count++;
    }
    /* An interrupted tdx-util -R may have installed articles above the
       old high water mark.  Never lower it for expired articles. */
    if (index->high < high) {
        warn("tradindexed: high water mark too low for %s: %lu < %lu", group,
             index->high, high);
        if (fix) {
            index->high = high;
            changed = true;
        }
    }
    if (index->low != low && entries != 0) {
        warn("tradindexed: low water mark incorrect for %s: %lu != %lu", group,
             low, index->low);
        if (fix) {
            index->low = low;
            changed = true;
        }
    }
    if (index->count != count) {
        warn("tradindexed: count incorrect for %s: %lu != %lu", group,
             (unsigned long) count, (unsigned long) index->count);
        if (fix) {
            index->count = count;
            changed = true;
        }
    }

    /* A group whose repair failed stays unavailable until one succeeds. */
    if (fix_inode) {
        index->indexinode = failed ? TDX_REPAIR_INODE : data->indexinode;
        changed = true;
    }

    /* All done.  Close things down and flush the data we changed, if
       necessary. */
    if (changed)
        inn_msync_page(index, sizeof(*index), MS_ASYNC);

end:
    tdx_data_close(data);
}
