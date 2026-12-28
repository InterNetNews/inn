/*  Test suite for storing overview data based on the Xref header field.
**
**  Written by Russ Allbery in 2005.
**
**  Various bug fixes, code and documentation improvements since then
**  in 2005-2010, 2014, 2015, 2018, 2021, 2026.
*/

#include "portable/system.h"

#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <sys/wait.h>

#include "../../storage/tradindexed/tdx-private.h"
#include "../../storage/tradindexed/tdx-structure.h"
#include "inn/buffer.h"
#include "inn/innconf.h"
#include "inn/libinn.h"
#include "inn/messages.h"
#include "inn/nntp.h"
#include "inn/ov.h"
#include "inn/overview.h"
#include "inn/storage.h"
#include "inn/vector.h"
#include "inn/wire.h"
#include "tap/basic.h"

/* Run the overview API on a copy of tdx-data.c whose file operations can
   be interrupted at chosen points.  Fail the next missing_data read-only
   DAT opens.  After the next one that succeeds, rename swap_data over it.
   Fail the next fail_index_open writable IDX opens.  Exit as a crash would
   once a rebuild has moved its old DAT aside.
   Record the group inode when the audit first repairs a record, and
   optionally fail that repair. */
static int missing_data;
static const char *swap_data;
static int fail_index_open;
static bool crash_after_backup;
static bool crash_after_data;
static bool fail_data_install;
static bool fail_repair;
static const ino_t *repair_inode;
static ino_t repair_inode_seen;
static bool repair_seen;
static int pause_rebuild_fd = -1;
static int continue_rebuild_fd = -1;
static unsigned int warning_count;

static void
count_warning(size_t length UNUSED, const char *format UNUSED,
              va_list args UNUSED, int error UNUSED)
{
    warning_count++;
}

static int
data_open(const char *path, int flags, mode_t mode)
{
    size_t length = strlen(path);
    bool reader_data = (flags & O_ACCMODE) == O_RDONLY && length >= 4
                       && strcmp(path + length - 4, ".DAT") == 0;
    int fd;

    if (reader_data && missing_data > 0) {
        missing_data--;
        errno = ENOENT;
        return -1;
    }
    if (fail_index_open > 0 && (flags & O_ACCMODE) == O_RDWR && length >= 4
        && strcmp(path + length - 4, ".IDX") == 0) {
        fail_index_open--;
        errno = EIO;
        return -1;
    }
    fd = open(path, flags, mode);
    if (reader_data && fd >= 0 && swap_data != NULL) {
        if (rename(swap_data, path) < 0)
            sysdie("Cannot rename %s to %s", swap_data, path);
        swap_data = NULL;
    }
    return fd;
}

/* Fail renames and unlinks during installation and its rollback. */
static bool fail_install;
static bool fail_remove_data;
static const char *remove_old_data;

static int
rebuild_unlink(const char *path)
{
    size_t length = strlen(path);
    if (fail_remove_data && length >= 4
        && strcmp(path + length - 4, ".DAT") == 0) {
        errno = EIO;
        return -1;
    }
    return unlink(path);
}

static int
rebuild_rename(const char *from, const char *to)
{
    size_t length = strlen(to);
    int status;

    if (fail_install
        && (strstr(from, ".IDX-NEW") || strstr(from, ".DAT-BAK"))) {
        errno = EIO;
        return -1;
    }
    if (fail_data_install && strstr(from, ".DAT-NEW") != NULL) {
        errno = EIO;
        return -1;
    }
    status = rename(from, to);
    if (status == 0 && pause_rebuild_fd >= 0 && length >= 8
        && strcmp(to + length - 8, ".DAT-BAK") == 0) {
        char signal;

        if (xwrite(pause_rebuild_fd, "1", 1) < 0
            || xread(continue_rebuild_fd, &signal, 1) < 0)
            _exit(2);
        close(pause_rebuild_fd);
        close(continue_rebuild_fd);
        pause_rebuild_fd = continue_rebuild_fd = -1;
    }
    if (status == 0 && crash_after_data && strstr(from, ".DAT-NEW") != NULL)
        _exit(0);
    if (status == 0 && crash_after_backup && length >= 8
        && strcmp(to + length - 8, ".DAT-BAK") == 0)
        _exit(0);
    return status;
}

static ssize_t
audit_xpwrite(int fd, const void *buffer, size_t size, off_t offset)
{
    if (repair_inode != NULL && !repair_seen) {
        repair_inode_seen = *repair_inode;
        repair_seen = true;
    }
    if (fail_repair) {
        errno = EIO;
        return -1;
    }
    return xpwrite(fd, buffer, size, offset);
}

#define open(path, flags, mode) data_open(path, flags, mode)
#define rename                  rebuild_rename
#define unlink                  rebuild_unlink
#define xpwrite(fd, buffer, size, offset) \
    audit_xpwrite(fd, buffer, size, offset)
#include "../../storage/tradindexed/tdx-data.c"
#undef open
#undef rename
#undef unlink
#undef xpwrite

/* Use a copy of tdx-group.c as well, so that another index handle can add a
   group just as tdx_index_add takes the index lock for the same group. */
static int resume_rebuild_fd = -1;
static bool fail_header_lock;
static struct group_index *racing_index;
static const char *racing_group;

static bool
index_lock_hook(int fd, enum inn_locktype type, bool block, off_t offset,
                off_t size)
{
    const char *group = racing_group;

    if (resume_rebuild_fd >= 0 && type == INN_LOCK_READ && offset != 0) {
        if (xwrite(resume_rebuild_fd, "1", 1) < 0)
            sysdie("Cannot resume rebuild");
        close(resume_rebuild_fd);
        resume_rebuild_fd = -1;
    }
    if (fail_header_lock && type == INN_LOCK_WRITE && offset == 0) {
        errno = ENOLCK;
        return false;
    }
    if (group != NULL && type == INN_LOCK_WRITE && offset == 0) {
        racing_group = NULL;
        if (!tdx_index_add(racing_index, group, 0, 0, NF_FLAG_OK_STRING))
            die("Cannot add %s from another index handle", group);
    }
    return inn_lock_range(fd, type, block, offset, size);
}

#define inn_lock_range(fd, type, block, offset, size) \
    index_lock_hook(fd, type, block, offset, size)
#include "../../storage/tradindexed/tdx-group.c"
#undef inn_lock_range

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

/* Two dot-stuffed header fields and two dot-stuffed body lines. */
static const char dotted[] = "..A: x\r\n..B: y\r\n\r\n..\r\n..z\r\n.\r\n";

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

/* Change which locks can be taken without affecting the mapped index or
   the group's open IDX and DAT files. */
static void
set_group_index_mode(int mode)
{
    struct stat index, st;
    int fd, replacement;

    replacement = open("ov-tmp/group.index", mode);
    if (replacement < 0 || fstat(replacement, &index) < 0)
        sysdie("Cannot reopen group.index");
    for (fd = 0; fd < replacement; fd++) {
        if (fstat(fd, &st) == 0 && st.st_dev == index.st_dev
            && st.st_ino == index.st_ino)
            break;
    }
    if (fd == replacement)
        die("Cannot find the open group.index");
    if (dup2(replacement, fd) < 0)
        sysdie("Cannot replace group.index descriptor");
    close(replacement);
}

/* Cancel an article after expiry has replaced the group's index file. */
static void
test_cancel_after_expire(int n, TOKEN token, TOKEN trash)
{
    char group[] = "example.cancel";
    const char *dat = "ov-tmp/e/c/example.cancel.DAT";
    const char *saved = "ov-tmp/e/c/example.cancel.saved";
    struct overview *overview;
    struct overview_group stats = {0, 0, 0, NF_FLAG_OK};
    struct overview_data article = {0}, result;
    struct overview_expire expire = {0};
    struct lookup present = {0, true};
    void *search;
    bool seen = false;
    ARTNUM low;
    TOKEN found;

    innconf->groupbaseexpiry = false;
    innconf->extraoverviewadvertised = vector_new();
    innconf->extraoverviewhidden = vector_new();
    overview = overview_open(OV_READ | OV_WRITE);
    if (overview == NULL || !overview_group_add(overview, group, &stats))
        die("Cannot create group %s", group);
    article.token = trash;
    article.overview =
        "Subject\tAuthor\tDate\t<example-3@example.com>\t\t100\t2";
    article.overlen = strlen(article.overview);
    if (!overview_add_xref(overview, "example.cancel:1", &article))
        die("Cannot add article to %s", group);
    article.token = token;
    if (!overview_add_xref(overview, "example.cancel:200", &article)
        || !overview_add_xref(overview, "example.cancel:201", &article)
        || !overview_add_xref(overview, "example.cancel:202", &article))
        die("Cannot add article to %s", group);
    search = overview_search_open(overview, group, 1, 201);
    if (search == NULL || !overview_search(overview, search, &result)
        || result.number != 1)
        die("Cannot start search in %s", group);
    expire.cookie = &present;
    expire.has_token = has_token;
    ok(n++, overview_expire(overview, group, &low, &expire));
    ok_int(n++, 3, present.calls);
    ok(n++, overview_cancel(overview, group, 200));

    /* The old search still owns its original mappings. */
    while (overview_search(overview, search, &result))
        if (result.number == 201)
            seen = true;
    ok(n++, seen);
    overview_search_close(overview, search);
    overview_close(overview);
    overview = overview_open(OV_READ | OV_WRITE);
    if (overview == NULL)
        die("Cannot reopen overview");
    ok(n++, !overview_token(overview, group, 200, &found));
    ok(n++, overview_token(overview, group, 202, &found));

    /* A failed lock must leave the record untouched. */
    set_group_index_mode(O_RDONLY);
    ok(n++, !overview_cancel(overview, group, 202));
    overview_close(overview);
    overview = overview_open(OV_READ | OV_WRITE);
    if (overview == NULL)
        die("Cannot reopen overview");
    ok(n++, overview_token(overview, group, 202, &found));

    /* Force a failure after opening the new IDX, even when run as root.
       The failed open must not leave closed descriptors in the cache. */
    ok(n++, overview_expire(overview, group, &low, &expire));
    if (rename(dat, saved) < 0 || mkdir(dat, 0755) < 0)
        sysdie("Cannot replace %s with a directory", dat);
    ok(n++, !overview_cancel(overview, group, 201));
    if (rmdir(dat) < 0 || rename(saved, dat) < 0)
        sysdie("Cannot restore %s", dat);
    ok(n++, overview_cancel(overview, group, 201));
    ok(n++, overview_add_xref(overview, "example.cancel:203", &article));
    overview_close(overview);
    overview = overview_open(OV_READ | OV_WRITE);
    if (overview == NULL)
        die("Cannot reopen overview");
    ok(n++, !overview_token(overview, group, 201, &found));
    ok(n++, overview_token(overview, group, 203, &found));
    overview_close(overview);

    /* A read without mmap keeps a private copy of IDX.  Cancelling
       must evict that copy from the writer's cache. */
    overview = overview_open(OV_READ | OV_WRITE);
    innconf->tradindexedmmap = false;
    ok(n++, overview_token(overview, group, 202, &found));
    if (!overview_cancel(overview, group, 202))
        die("Cannot cancel copied overview entry");
    ok(n++, !overview_token(overview, group, 202, &found));
    /* Release the second copied cache entry before restoring mmap. */
    if (!overview_cancel(overview, group, 202))
        die("Cannot release copied overview entry");
    innconf->tradindexedmmap = true;
    overview_close(overview);
    vector_free(innconf->extraoverviewadvertised);
    vector_free(innconf->extraoverviewhidden);
}

/* Open group.index without mmap, then have a writer lower the group's
   base before the reader first opens the group files. */
static void
test_reader(int n, TOKEN token)
{
    struct overview *overview;
    struct overview_data article = {0};
    const char *index = "ov-tmp/e/p/example.pack.IDX";
    const char *new_index = "ov-tmp/e/p/example.pack.IDX-NEW";
    struct overview_group stats = {0, 0, 0, NF_FLAG_OK};
    struct stat st;
    int fd;
    TOKEN found;
    pid_t pid;
    int status;

    innconf->tradindexedmmap = false;
    overview = overview_open(OV_READ);
    if (overview == NULL)
        die("Cannot open overview without mmap");
    pid = fork();
    if (pid < 0)
        sysdie("Cannot fork overview writer");
    if (pid == 0) {
        alarm(5);
        overview_close(overview);
        innconf->tradindexedmmap = true;
        overview = overview_open(OV_READ | OV_WRITE);
        article.token = token;
        article.overview =
            "Subject\tAuthor\tDate\t<early@example.com>\t\t100\t2";
        article.overlen = strlen(article.overview);
        if (overview == NULL
            || !overview_add_xref(overview, "example.cancel:1", &article))
            _exit(1);
        overview_close(overview);
        _exit(0);
    }
    alarm(10);
    if (waitpid(pid, &status, 0) != pid || !WIFEXITED(status)
        || WEXITSTATUS(status) != 0)
        die("Cannot lower the base of example.cancel");
    alarm(0);
    ok(n++, overview_token(overview, "example.cancel", 1, &found));
    ok(n++, overview_token(overview, "example.cancel", 203, &found));
    overview_close(overview);
    innconf->tradindexedmmap = true;

    /* Leave an oversized temporary index behind, as a failed rebuild
       could.  An add below the old base must discard its stale tail. */
    overview = overview_open(OV_READ | OV_WRITE);
    article.token = token;
    article.overview = "Subject\tAuthor\tDate\t<early@example.com>\t\t100\t2";
    article.overlen = strlen(article.overview);
    if (overview == NULL
        || !overview_group_add(overview, "example.pack", &stats)
        || !overview_add_xref(overview, "example.pack:500", &article))
        die("Cannot create example.pack");
    fd = open(new_index, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0 || ftruncate(fd, 1024 * 1024) < 0 || close(fd) < 0)
        sysdie("Cannot create oversized %s", new_index);
    if (!overview_add_xref(overview, "example.pack:1", &article))
        die("Cannot repack example.pack");
    ok(n++, stat(index, &st) == 0 && st.st_size < 1024 * 1024);
    overview_close(overview);
}

/* Drop the article and force the final rename of the new index to fail. */
static bool
discard_index(void *cookie, const char *message_id UNUSED)
{
    const char *path = cookie;

    if (unlink(path) < 0)
        sysdie("Cannot remove %s", path);
    return false;
}

/* A failed rebuild must leave the old group files and metadata in use. */
static void
test_rebuild_failure(int n, TOKEN token)
{
    char group[] = "example.rebuild";
    char new_index[] = "ov-tmp/e/r/example.rebuild.IDX-NEW";
    const char *data = "ov-tmp/e/r/example.rebuild.DAT";
    const char *new_data = "ov-tmp/e/r/example.rebuild.DAT-NEW";
    const char *backup = "ov-tmp/e/r/example.rebuild.DAT-BAK";
    struct overview *overview;
    struct overview_group stats = {0, 0, 0, NF_FLAG_OK};
    struct overview_data article = {0}, result;
    struct overview_expire expire = {0};
    struct stat before, after;
    const char *index = "ov-tmp/e/r/example.rebuild.IDX";
    const char *copy = "ov-tmp/e/r/example.rebuild.copy";
    struct group_index *group_index;
    struct group_entry *group_entry;
    char *contents;
    int fd;
    void *search;
    ARTNUM low;
    TOKEN found;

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
    if (!overview_add_xref(overview, "example.rebuild:1", &article))
        die("Cannot add article to %s", group);
    if (stat(data, &before) < 0)
        sysdie("Cannot stat %s", data);
    expire.cookie = new_index;
    expire.has_token = discard_index;
    ok(n++, !overview_expire(overview, group, &low, &expire));
    overview_close(overview);

    /* Reopen to check the files on disk, not the cached descriptors. */
    overview = overview_open(OV_READ | OV_WRITE);
    if (overview == NULL)
        die("Cannot reopen overview");
    ok(n++, stat(data, &after) == 0 && before.st_ino == after.st_ino);
    ok(n++, access(new_data, F_OK) < 0 && errno == ENOENT);
    ok(n++, overview_group(overview, group, &stats) && stats.count == 1);

    /* A writer must take a read lock before opening the files.  Leave
       DAT absent so that even a premature open with O_CREAT is visible. */
    if (rename(data, backup) < 0)
        sysdie("Cannot save %s", data);
    set_group_index_mode(O_WRONLY);
    ok(n++, !overview_token(overview, group, 1, &found));
    ok(n++, access(data, F_OK) < 0 && errno == ENOENT);
    if (rename(backup, data) < 0)
        sysdie("Cannot restore %s", data);
    set_group_index_mode(O_RDWR);
    ok(n++, overview_token(overview, group, 1, &found));

    /* A cached append still needs a write lock, but no new read lock. */
    set_group_index_mode(O_RDONLY);
    ok(n++, !overview_add_xref(overview, "example.rebuild:2", &article));
    set_group_index_mode(O_WRONLY);
    ok(n++, overview_add_xref(overview, "example.rebuild:2", &article));
    set_group_index_mode(O_RDWR);

    /* Replacing IDX forces a cached reopen.  If opening DAT then fails,
       the next add must try the reopen again. */
    contents = ReadInFile(index, &before);
    if (contents == NULL)
        sysdie("Cannot read %s", index);
    fd = open(copy, O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0 || xwrite(fd, contents, before.st_size) < 0 || close(fd) < 0
        || rename(copy, index) < 0)
        sysdie("Cannot replace %s", index);
    free(contents);
    if (stat(index, &after) < 0)
        sysdie("Cannot stat %s", index);
    group_index = tdx_index_open(true);
    group_entry = tdx_index_entry(group_index, group);
    if (group_entry == NULL)
        die("Cannot find group %s", group);
    group_entry->indexinode = after.st_ino;
    tdx_index_close(group_index);
    if (rename(data, backup) < 0 || mkdir(data, 0755) < 0)
        sysdie("Cannot replace %s with a directory", data);
    ok(n++, !overview_add_xref(overview, "example.rebuild:3", &article));
    if (rmdir(data) < 0 || rename(backup, data) < 0)
        sysdie("Cannot restore %s", data);
    ok(n++, overview_add_xref(overview, "example.rebuild:3", &article));

    /* Replacing IDX without updating the group inode must make a
       cancellation fail before it can blank the new index. */
    contents = ReadInFile(index, &before);
    if (contents == NULL)
        sysdie("Cannot read %s", index);
    fd = open(copy, O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0 || xwrite(fd, contents, before.st_size) < 0 || close(fd) < 0
        || rename(copy, index) < 0)
        sysdie("Cannot replace %s", index);
    free(contents);
    ok(n++, !overview_cancel(overview, group, 2));
    ok(n++, overview_token(overview, group, 2, &found));
    /* Restore the group inode so that the reader checks below see an
       installed pair. */
    if (stat(index, &after) < 0)
        sysdie("Cannot stat %s", index);
    group_index = tdx_index_open(true);
    group_entry = tdx_index_entry(group_index, group);
    if (group_entry == NULL)
        die("Cannot find group %s", group);
    group_entry->indexinode = after.st_ino;
    tdx_index_close(group_index);
    overview_close(overview);

    /* The index alone would still return the token for a lost write. */
    overview = overview_open(OV_READ);
    if (overview == NULL)
        die("Cannot reopen overview");
    /* A reader that maps group.index opens an installed pair unlocked. */
    set_group_index_mode(O_WRONLY);
    ok(n++, overview_token(overview, group, 2, &found));
    set_group_index_mode(O_RDONLY);
    search = overview_search_open(overview, group, 2, 2);
    ok(n++, search != NULL && overview_search(overview, search, &result)
                && result.overlen >= 2
                && memcmp(result.overview, "2\t", 2) == 0);
    if (search != NULL)
        overview_search_close(overview, search);
    overview_close(overview);

    /* A reader without mmap must lock to reread its copy of the entry. */
    innconf->tradindexedmmap = false;
    overview = overview_open(OV_READ);
    if (overview == NULL)
        die("Cannot reopen overview without mmap");
    set_group_index_mode(O_WRONLY);
    ok(n++, !overview_token(overview, group, 2, &found));
    overview_close(overview);
    innconf->tradindexedmmap = true;

    /* Installing a rebuild briefly leaves no DAT.  A reader that cannot
       open it must retry under the group lock. */
    overview = overview_open(OV_READ);
    if (overview == NULL)
        die("Cannot reopen overview");
    missing_data = 1;
    ok(n++, overview_token(overview, group, 1, &found) && missing_data == 0);
    overview_close(overview);

    /* A reader can open the old IDX and then the DAT installed by a rebuild
       whose IDX rename fails.  The rollback restores the old base and inode,
       so only the DAT check catches the discarded file.  Mark article 1 in
       that copy to see which file a search uses. */
    contents = ReadInFile(data, &before);
    if (contents == NULL || before.st_size < 2 || contents[0] != '1')
        die("Cannot read article 1 from %s", data);
    contents[0] = '9';
    fd = open(copy, O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0 || xwrite(fd, contents, before.st_size) < 0 || close(fd) < 0
        || rename(data, backup) < 0 || rename(copy, data) < 0)
        sysdie("Cannot install a discarded copy of %s", data);
    free(contents);
    overview = overview_open(OV_READ);
    if (overview == NULL)
        die("Cannot reopen overview");
    swap_data = backup;
    search = overview_search_open(overview, group, 1, 1);
    ok(n++, swap_data == NULL && search != NULL
                && overview_search(overview, search, &result)
                && result.overlen >= 2
                && memcmp(result.overview, "1\t", 2) == 0);
    if (search != NULL)
        overview_search_close(overview, search);
    overview_close(overview);
    vector_free(innconf->extraoverviewadvertised);
    vector_free(innconf->extraoverviewhidden);
}

/* Expire all but the second article in a group.  Optionally remove the
   old DAT while the rebuild runs. */
static bool
retain_second(void *cookie, const char *message_id UNUSED)
{
    int *calls = cookie;

    if (++*calls != 2)
        return false;
    if (remove_old_data != NULL && unlink(remove_old_data) < 0)
        sysdie("Cannot remove old DAT");
    return true;
}

/* Without the staged index, repair must audit the old pair under the
   published base.  Failed corrections must keep the group refused. */
static void
test_interrupted_install(int n, TOKEN token)
{
    const char *group = "example.crash";
    const char *idx = "ov-tmp/e/c/example.crash.IDX";
    const char *dat = "ov-tmp/e/c/example.crash.DAT";
    const char *backup = "ov-tmp/e/c/example.crash.DAT-BAK";
    const char *saved = "ov-tmp/e/c/example.crash.saved";
    struct overview_group stats = {0, 0, 0, NF_FLAG_OK};
    struct overview_data article = {0}, result;
    struct overview_expire expire = {0};
    struct overview *overview;
    struct group_index *index;
    struct group_entry *entry;
    struct stat before, st;
    void *search;
    ARTNUM low;
    TOKEN found;
    pid_t pid;
    int calls = 0, status;
    bool stray = false, kept;

    innconf->groupbaseexpiry = false;
    innconf->extraoverviewadvertised = vector_new();
    innconf->extraoverviewhidden = vector_new();
    article.token = token;
    article.overview = "Subject\tAuthor\tDate\t<crash@example.com>\t\t100\t2";
    article.overlen = strlen(article.overview);
    overview = overview_open(OV_READ | OV_WRITE);
    if (overview == NULL || !overview_group_add(overview, group, &stats)
        || !overview_add_xref(overview, "example.crash:200", &article)
        || !overview_add_xref(overview, "example.crash:300", &article)
        || stat(dat, &before) < 0)
        die("Cannot create group %s", group);
    overview_close(overview);

    /* Dropping article 200 raises the base of the new files. */
    fflush(stdout);
    pid = fork();
    if (pid < 0)
        sysdie("Cannot fork expiration");
    if (pid == 0) {
        alarm(5);
        overview = overview_open(OV_READ | OV_WRITE);
        expire.cookie = &calls;
        expire.has_token = retain_second;
        crash_after_backup = true;
        if (overview != NULL)
            overview_expire(overview, group, &low, &expire);
        _exit(1);
    }
    alarm(10);
    if (waitpid(pid, &status, 0) != pid || !WIFEXITED(status)
        || WEXITSTATUS(status) != 0 || access(dat, F_OK) == 0
        || stat(backup, &st) < 0 || st.st_ino != before.st_ino)
        die("Expiration did not stop after moving %s aside", dat);
    alarm(0);

    overview = overview_open(OV_READ | OV_WRITE);
    if (overview == NULL)
        die("Cannot reopen overview");
    ok(n++, !overview_add_xref(overview, "example.crash:301", &article));
    ok(n++, access(dat, F_OK) < 0 && errno == ENOENT);
    overview_close(overview);

    /* Exercise fallback when the completed rebuild is no longer available. */
    if (unlink("ov-tmp/e/c/example.crash.IDX-NEW") < 0)
        sysdie("Cannot remove rebuilt index");
    if (stat(idx, &st) < 0)
        sysdie("Cannot stat %s", idx);
    index = tdx_index_open(true);
    entry = tdx_index_entry(index, group);
    if (entry == NULL || !tdx_index_rebuild_start(index, entry))
        die("Cannot lock group %s", group);

    /* After restoring DAT, the old IDX pairs with it under the new base.  If
       the repair then cannot open IDX, the group must stay refused. */
    if (rename(idx, saved) < 0 || mkdir(idx, 0755) < 0)
        sysdie("Cannot block %s", idx);
    tdx_data_audit(group, entry, true);
    if (rmdir(idx) < 0 || rename(saved, idx) < 0)
        sysdie("Cannot unblock %s", idx);
    tdx_index_rebuild_abort(index, entry);
    overview = overview_open(OV_READ);
    if (overview == NULL)
        die("Cannot open group %s", group);
    ok(n++, entry->indexinode == TDX_REPAIR_INODE && access(backup, F_OK) < 0
                && !overview_token(overview, group, 300, &found));
    overview_close(overview);
    if (!tdx_index_rebuild_start(index, entry))
        die("Cannot lock group %s", group);

    fail_repair = true;
    tdx_data_audit(group, entry, true);
    fail_repair = false;
    kept = entry->indexinode != st.st_ino;
    repair_inode = &entry->indexinode;
    /* The private index copy still contains both invalid records after
       repair clears them on disk.  Neither may affect the range or count. */
    innconf->tradindexedmmap = false;
    tdx_data_audit(group, entry, true);
    innconf->tradindexedmmap = true;
    repair_inode = NULL;
    ok(n++, entry->count == 0 && entry->high == 300);
    ok(n++, kept && repair_seen && repair_inode_seen != st.st_ino
                && entry->indexinode == st.st_ino);
    tdx_index_rebuild_abort(index, entry);
    tdx_index_close(index);
    ok(n++, stat(dat, &st) == 0 && st.st_ino == before.st_ino);

    overview = overview_open(OV_READ | OV_WRITE);
    if (overview == NULL)
        die("Cannot reopen repaired overview");
    search = overview_search_open(overview, group, 1, 400);
    while (search != NULL && overview_search(overview, search, &result))
        if (strtoul(result.overview, NULL, 10) != result.number)
            stray = true;
    if (search != NULL)
        overview_search_close(overview, search);
    ok(n++, !stray && !overview_token(overview, group, 300, &found));
    ok(n++, overview_add_xref(overview, "example.crash:301", &article)
                && overview_token(overview, group, 301, &found));
    overview_close(overview);
    vector_free(innconf->extraoverviewadvertised);
    vector_free(innconf->extraoverviewhidden);
}

/* Repair an interrupted install with a writer still caching the old pair.
   Failed repairs must preserve both the published inode and the saved
   files, and a retry must retain article 300 under its original number. */
static void
test_recover_install(int n, TOKEN token, bool installed_data)
{
    const char *group =
        installed_data ? "example.recover1" : "example.recover0";
    struct overview_group stats = {0, 0, 0, NF_FLAG_OK};
    struct overview_data article = {0};
    struct overview_expire expire = {0};
    struct overview *overview;
    struct group_index *index;
    struct group_entry *entry;
    struct group_data *data;
    struct group_index *reader;
    struct search *search;
    struct article result;
    struct stat st;
    char *path, *idx, *dat, *newidx, *newdat, *backup, *xref;
    ARTNUM low;
    TOKEN found;
    ino_t inode;
    pid_t pid;
    int calls = 0, status, fd;
    char saved;

    path = group_path(group);
    idx = concat(path, ".IDX", (char *) 0);
    dat = concat(path, ".DAT", (char *) 0);
    newidx = concat(path, ".IDX-NEW", (char *) 0);
    newdat = concat(path, ".DAT-NEW", (char *) 0);
    backup = concat(path, ".DAT-BAK", (char *) 0);
    innconf->groupbaseexpiry = false;
    innconf->extraoverviewadvertised = vector_new();
    innconf->extraoverviewhidden = vector_new();
    article.token = token;
    article.overview =
        "Subject\tAuthor\tDate\t<recover@example.com>\t\t100\t2";
    article.overlen = strlen(article.overview);
    overview = overview_open(OV_READ | OV_WRITE);
    xasprintf(&xref, "%s:200 %s:300", group, group);
    if (overview == NULL || !overview_group_add(overview, group, &stats)
        || !overview_add_xref(overview, xref, &article))
        die("Cannot create group %s", group);
    free(xref);

    fflush(stdout);
    pid = fork();
    if (pid < 0)
        sysdie("Cannot fork expiration");
    if (pid == 0) {
        alarm(5);
        overview_close(overview);
        overview = overview_open(OV_READ | OV_WRITE);
        expire.cookie = &calls;
        expire.has_token = retain_second;
        crash_after_backup = !installed_data;
        crash_after_data = installed_data;
        if (overview != NULL)
            overview_expire(overview, group, &low, &expire);
        _exit(1);
    }
    alarm(10);
    if (waitpid(pid, &status, 0) != pid || !WIFEXITED(status)
        || WEXITSTATUS(status) != 0 || stat(backup, &st) < 0
        || stat(newidx, &st) < 0)
        die("Expiration did not stop during installation");
    alarm(0);
    inode = st.st_ino;
    index = tdx_index_open(true);
    entry = tdx_index_entry(index, group);
    if (entry == NULL || !tdx_index_rebuild_start(index, entry))
        die("Cannot lock group %s", group);
    ok(n++, entry->indexinode == inode && entry->base == 172);

    /* Auditing without -F must preserve the interrupted installation. */
    tdx_data_audit(group, entry, false);
    ok(n++, stat(newidx, &st) == 0 && access(backup, F_OK) == 0
                && entry->indexinode == inode);

    /* Unrelated staging files must not be treated as the published rebuild. */
    entry->indexinode = 0;
    tdx_data_audit(group, entry, true);
    ok(n++, access(newidx, F_OK) == 0 && access(backup, F_OK) == 0
                && entry->indexinode == 0);
    entry->indexinode = inode;

    /* Do not install a pair whose overview data fails validation. */
    fd = open(installed_data ? dat : newdat, O_RDWR);
    if (fd < 0 || xread(fd, &saved, 1) < 0 || xpwrite(fd, "x", 1, 0) != 1)
        sysdie("Cannot damage rebuilt data");
    tdx_data_audit(group, entry, true);
    ok(n++, access(newidx, F_OK) == 0 && access(backup, F_OK) == 0
                && entry->indexinode == inode);
    if (xpwrite(fd, &saved, 1, 0) != 1 || close(fd) < 0)
        sysdie("Cannot restore rebuilt data");

    /* A second tdx-util -R must not reuse the files needed by -F. */
    data = tdx_data_rebuild_start(group);
    ok(n++, data == NULL && stat(newidx, &st) == 0 && st.st_ino == inode
                && access(backup, F_OK) == 0);
    if (data != NULL)
        tdx_data_close(data);

    /* A failed data rename leaves the staged pair available for retry. */
    if (!installed_data) {
        fail_data_install = true;
        tdx_data_audit(group, entry, true);
        fail_data_install = false;
        ok(n++, access(newdat, F_OK) == 0 && access(newidx, F_OK) == 0
                    && access(backup, F_OK) == 0
                    && entry->indexinode == inode);
    } else
        ok(n++, access(newdat, F_OK) < 0 && errno == ENOENT);

    /* Fail after installing DAT.  Opens must refuse this mixed pair.
       Keep the original cached writer untouched until repair succeeds. */
    fail_install = true;
    tdx_data_audit(group, entry, true);
    fail_install = false;
    ok(n++, access(newdat, F_OK) < 0 && access(newidx, F_OK) == 0
                && access(backup, F_OK) == 0 && entry->indexinode == inode);
    tdx_index_rebuild_abort(index, entry);
    data = tdx_data_open(index, group, entry);
    ok(n++, data == NULL);
    if (data != NULL)
        tdx_data_close(data);
    reader = tdx_index_open(false);
    if (reader == NULL)
        die("Cannot open reader index");
    warning_count = 0;
    message_handlers_warn(1, count_warning);
    data = tdx_data_open(reader, group, NULL);
    message_handlers_warn(1, message_log_stderr);
    ok(n++, data == NULL);
    ok(n++, warning_count == 1);
    if (data != NULL)
        tdx_data_close(data);
    tdx_index_close(reader);
    if (!tdx_index_rebuild_start(index, entry))
        die("Cannot relock group %s", group);
    /* An interrupted tdx-util -R can leave the old high water mark
       below the rebuilt range.  An expired article can leave it above. */
    entry->high = installed_data ? 200 : 400;
    tdx_data_audit(group, entry, true);
    ok(n++, entry->indexinode == inode && entry->count == 1
                && stat(idx, &st) == 0 && st.st_ino == inode
                && access(backup, F_OK) < 0 && access(newidx, F_OK) < 0);
    ok(n++, entry->low == 300 && entry->high == (installed_data ? 300 : 400));
    tdx_index_rebuild_abort(index, entry);

    /* The next add would itself raise a stale high water mark. */
    data = tdx_data_open(index, group, entry);
    search =
        data == NULL ? NULL : tdx_search_open(data, 300, 300, entry->high);
    ok(n++,
       search != NULL && tdx_search(search, &result) && result.number == 300);
    if (search != NULL)
        tdx_search_close(search);
    else if (data != NULL)
        tdx_data_close(data);
    tdx_index_close(index);

    xasprintf(&xref, "%s:301", group);
    ok(n++, overview_add_xref(overview, xref, &article));
    free(xref);
    overview_close(overview);
    overview = overview_open(OV_READ);
    if (overview == NULL)
        die("Cannot reopen group %s", group);
    ok(n++, overview_token(overview, group, 300, &found));
    ok(n++, overview_token(overview, group, 301, &found));
    ok(n++, !overview_token(overview, group, 401, &found));
    overview_close(overview);
    vector_free(innconf->extraoverviewadvertised);
    vector_free(innconf->extraoverviewhidden);
    free(backup);
    free(newdat);
    free(newidx);
    free(dat);
    free(idx);
    free(path);
}

/* Pause a real expiration after saving DAT.  A mapped reader must retry
   under the lock without warning about an installation still in progress. */
static void
test_reader_during_rebuild(int n, TOKEN token)
{
    const char *group = "example.reader";
    struct overview_group stats = {0, 0, 0, NF_FLAG_OK};
    struct overview_data article = {0};
    struct overview_expire expire = {0};
    struct overview *overview;
    struct group_index *index;
    struct group_data *data;
    int ready[2], resume[2], calls = 0, status;
    ARTNUM low;
    pid_t pid;
    char signal;

    innconf->groupbaseexpiry = false;
    innconf->extraoverviewadvertised = vector_new();
    innconf->extraoverviewhidden = vector_new();
    article.token = token;
    article.overview = "Subject\tAuthor\tDate\t<reader@example.com>\t\t100\t2";
    article.overlen = strlen(article.overview);
    overview = overview_open(OV_READ | OV_WRITE);
    if (overview == NULL || !overview_group_add(overview, group, &stats)
        || !overview_add_xref(
            overview, "example.reader:200 example.reader:300", &article))
        die("Cannot create group %s", group);
    overview_close(overview);

    if (pipe(ready) < 0 || pipe(resume) < 0)
        sysdie("Cannot create rebuild pipes");
    fflush(stdout);
    pid = fork();
    if (pid < 0)
        sysdie("Cannot fork expiration");
    if (pid == 0) {
        bool expired;

        alarm(5);
        close(ready[0]);
        close(resume[1]);
        pause_rebuild_fd = ready[1];
        continue_rebuild_fd = resume[0];
        overview = overview_open(OV_READ | OV_WRITE);
        expire.cookie = &calls;
        expire.has_token = retain_second;
        expired = overview != NULL
                  && overview_expire(overview, group, &low, &expire);
        overview_close(overview);
        _exit(expired ? 0 : 1);
    }
    alarm(10);
    close(ready[1]);
    close(resume[0]);
    if (xread(ready[0], &signal, 1) < 0)
        sysdie("Cannot wait for rebuild");
    close(ready[0]);
    index = tdx_index_open(false);
    if (index == NULL)
        die("Cannot open mapped reader index");
    resume_rebuild_fd = resume[1];
    warning_count = 0;
    message_handlers_warn(1, count_warning);
    data = tdx_data_open(index, group, NULL);
    message_handlers_warn(1, message_log_stderr);
    ok(n++, warning_count == 0);
    ok(n++, data != NULL && tdx_article_entry(data, 300, data->high) != NULL);
    ok(n++, resume_rebuild_fd == -1);
    if (resume_rebuild_fd >= 0) {
        close(resume_rebuild_fd);
        resume_rebuild_fd = -1;
    }
    if (data != NULL)
        tdx_data_close(data);
    tdx_index_close(index);
    if (waitpid(pid, &status, 0) != pid)
        sysdie("Cannot wait for expiration");
    ok(n++, WIFEXITED(status) && WEXITSTATUS(status) == 0);
    alarm(0);
    vector_free(innconf->extraoverviewadvertised);
    vector_free(innconf->extraoverviewhidden);
}

/* A process cannot see its own record locks with F_GETLK.  Check from a
   child while expiration is copying articles into the new files. */
static bool
check_expire_lock(void *cookie, const char *message_id)
{
    pid_t pid;
    int status;

    pid = fork();
    if (pid < 0)
        sysdie("Cannot fork to check expiration lock");
    if (pid == 0) {
        struct flock lock = {0};
        int fd;

        alarm(5);
        fd = open("ov-tmp/group.index", O_RDONLY);
        lock.l_type = F_RDLCK;
        lock.l_whence = SEEK_SET;
        if (fd < 0 || fcntl(fd, F_GETLK, &lock) < 0)
            _exit(2);
        _exit(lock.l_type == F_WRLCK && lock.l_pid == getppid() ? 0 : 1);
    }
    alarm(10);
    if (waitpid(pid, &status, 0) != pid || !WIFEXITED(status)
        || WEXITSTATUS(status) != 0)
        die("Expiration did not hold the group write lock");
    alarm(0);
    return has_token(cookie, message_id);
}

/* Use the article in tradspool to exercise both expiration interfaces.
   A direct stat will always find the article, even if the callback doesn't. */
static void
test_expire(int n, TOKEN token, TOKEN trash)
{
    char group[] = "example.expire";
    const char *idx = "ov-tmp/e/e/example.expire.IDX";
    const char *copy = "ov-tmp/e/e/example.expire.copy";
    struct stat st;
    char *contents;
    int fd;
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

    /* Give the index a new inode without changing its contents. */
    contents = ReadInFile(idx, &st);
    if (contents == NULL)
        sysdie("Cannot read %s", idx);
    fd = open(copy, O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0 || xwrite(fd, contents, st.st_size) < 0 || close(fd) < 0
        || rename(copy, idx) < 0)
        sysdie("Cannot replace %s", idx);
    free(contents);
    expire.cookie = &present;
    expire.has_token = check_expire_lock;
    ok(n++, overview_expire(overview, group, &low, &expire));
    ok_int(n++, 1, present.calls);
    ok(n++, overview_group(overview, group, &stats));
    ok_int(n++, 1, stats.count);
    expire.has_token = has_token;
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

    /* Exercise the overview-line allocation with the largest article number
       on a 64-bit system.  ARTxrefslave() skips unknown groups without
       validating their numbers, but OVadd() still parses those entries.
       Run under ASan to detect a short allocation reliably; allocator
       padding may hide the overwrite in a normal build. */
    {
        const char suffix[] = "\tXref: news.example example.test1:6 "
                              "unknown.group:18446744073709551615";
        const size_t length = BIG_BUFFER + 100;
        char *boundary = xmalloc(length);

        memset(boundary, 'A', length - (sizeof(suffix) - 1));
        memcpy(boundary + length - (sizeof(suffix) - 1), suffix,
               sizeof(suffix) - 1);
        ok(n++, OVadd(faketoken, boundary, length, 0, 0) == OVADDCOMPLETED);
        free(boundary);
    }
    OVclose();
    vector_free(innconf->extraoverviewadvertised);
    vector_free(innconf->extraoverviewhidden);
}

/* A group whose files cannot be created is still added.  Its adds fail
   until the files can be created, and the first add after that records the
   index inode that cancellation checks. */
static void
test_create_failure(int n, TOKEN token)
{
    struct overview_group stats = {0, 0, 0, NF_FLAG_OK};
    struct overview_data article = {0};
    struct overview *overview;
    char *group, *path, *xref;
    TOKEN found;
    unsigned int cache, suffix;

    article.token = token;
    article.overview = "Subject\tAuthor\tDate\t<create@example.com>\t\t100\t2";
    article.overlen = strlen(article.overview);
    for (cache = 0; cache < 2; cache++) {
        innconf->overcachesize = cache ? 20 : 0;
        overview = overview_open(OV_READ | OV_WRITE);
        if (overview == NULL)
            die("Cannot open overview");
        for (suffix = 0; suffix < 2; suffix++) {
            xasprintf(&group, "example.create%u%u", cache, suffix);
            xasprintf(&path, "ov-tmp/e/c/%s.%s", group,
                      suffix ? "IDX" : "DAT");
            xasprintf(&xref, "%s:200", group);
            if (mkdir(path, 0755) < 0)
                sysdie("Cannot block %s", path);
            ok(n++, overview_group_add(overview, group, &stats));
            ok(n++, !overview_add_xref(overview, xref, &article));
            if (rmdir(path) < 0)
                sysdie("Cannot unblock %s", path);
            ok(n++, overview_add_xref(overview, xref, &article));
            ok(n++, overview_cancel(overview, group, 200));
            ok(n++, !overview_token(overview, group, 200, &found));
            free(xref);
            free(path);
            free(group);
        }
        overview_close(overview);
    }
    innconf->overcachesize = 20;
}

/* Older versions could leave a group in use with index inode zero.  It must
   allow cancellation even before the next add records the inode. */
static void
test_zero_inode(int n, TOKEN token)
{
    const char *group = "example.zero";
    struct overview_group stats = {0, 0, 0, NF_FLAG_OK};
    struct overview_data article = {0};
    struct overview *overview;
    struct group_index *index;
    struct group_entry *entry;
    TOKEN found;

    article.token = token;
    article.overview = "Subject\tAuthor\tDate\t<zero@example.com>\t\t100\t2";
    article.overlen = strlen(article.overview);
    overview = overview_open(OV_READ | OV_WRITE);
    if (overview == NULL || !overview_group_add(overview, group, &stats)
        || !overview_add_xref(overview, "example.zero:1", &article))
        die("Cannot create zero-inode group");
    overview_close(overview);
    index = tdx_index_open(true);
    entry = tdx_index_entry(index, group);
    if (entry == NULL || !tdx_index_rebuild_start(index, entry))
        die("Cannot lock zero-inode group");
    entry->indexinode = 0;
    tdx_index_rebuild_abort(index, entry);
    overview = overview_open(OV_READ);
    if (overview == NULL)
        die("Cannot open zero-inode group");
    ok(n++, overview_token(overview, group, 1, &found));
    overview_close(overview);
    overview = overview_open(OV_READ | OV_WRITE);
    if (overview == NULL)
        die("Cannot reopen zero-inode group");
    ok(n++, overview_cancel(overview, group, 1)
                && !overview_token(overview, group, 1, &found));
    ok(n++, overview_add_xref(overview, "example.zero:2", &article)
                && entry->indexinode != 0);
    overview_close(overview);
    tdx_index_close(index);
}

/* If restoring DAT fails too, no new operation may use the mixed pair or
   delete the backup. Cached searches still own a consistent old pair. */
static void
test_rollback_failure(int n, TOKEN token)
{
    const char *group = "example.rollback";
    const char *dat = "ov-tmp/e/r/example.rollback.DAT";
    const char *backup = "ov-tmp/e/r/example.rollback.DAT-BAK";
    struct overview_group stats = {0, 0, 0, NF_FLAG_OK};
    struct overview_data article = {0};
    struct overview_expire expire = {0};
    struct overview *overview;
    struct stat before, after;
    ARTNUM low;
    TOKEN found;
    int calls = 0;
    struct group_index *index;
    struct group_entry *entry;

    innconf->groupbaseexpiry = false;
    innconf->extraoverviewadvertised = vector_new();
    innconf->extraoverviewhidden = vector_new();
    overview = overview_open(OV_READ | OV_WRITE);
    article.token = token;
    article.overview =
        "Subject\tAuthor\tDate\t<example-3@example.com>\t\t100\t2";
    article.overlen = strlen(article.overview);
    if (overview == NULL || !overview_group_add(overview, group, &stats)
        || !overview_add_xref(overview, "example.rollback:1", &article)
        || !overview_add_xref(overview, "example.rollback:2", &article)
        || stat(dat, &before) < 0)
        die("Cannot create rollback test group");
    expire.has_token = retain_second;
    expire.cookie = &calls;
    fail_install = true;
    ok(n++, !overview_expire(overview, group, &low, &expire));
    fail_install = false;
    ok(n++, stat(backup, &after) == 0 && before.st_ino == after.st_ino);
    ok(n++, !overview_add_xref(overview, "example.rollback:3", &article));
    ok(n++, !overview_cancel(overview, group, 1));
    ok(n++, !overview_expire(overview, group, &low, &expire));
    ok(n++, stat(backup, &after) == 0 && before.st_ino == after.st_ino);
    overview_close(overview);
    overview = overview_open(OV_READ);
    if (overview == NULL)
        die("Cannot reopen overview");
    ok(n++, !overview_token(overview, group, 1, &found));
    ok(n++, overview_search_open(overview, group, 1, 1) == NULL);
    overview_close(overview);

    index = tdx_index_open(true);
    entry = tdx_index_entry(index, group);
    if (entry == NULL || !tdx_index_rebuild_start(index, entry))
        die("Cannot lock rollback test group");
    if (unlink(dat) < 0 || mkdir(dat, 0755) < 0)
        sysdie("Cannot block rollback repair");
    tdx_data_audit(group, entry, true);
    ok(n++, entry->indexinode == TDX_REPAIR_INODE && stat(backup, &after) == 0
                && before.st_ino == after.st_ino);
    if (rmdir(dat) < 0)
        sysdie("Cannot unblock rollback repair");
    tdx_data_audit(group, entry, true);
    tdx_index_rebuild_abort(index, entry);
    tdx_index_close(index);
    ok(n++, stat(dat, &after) == 0 && before.st_ino == after.st_ino);
    overview = overview_open(OV_READ);
    if (overview == NULL)
        die("Cannot reopen repaired overview");
    ok(n++, overview_token(overview, group, 1, &found));
    ok(n++, overview_token(overview, group, 2, &found));
    overview_close(overview);
    vector_free(innconf->extraoverviewadvertised);
    vector_free(innconf->extraoverviewhidden);
}

/* A failed rollback can have no backup if DAT was already missing. The
   explicit repair must check the remaining records and enable new writes. */
static void
test_rollback_without_backup(int n, TOKEN token)
{
    const char *group = "example.nobackup";
    const char *dat = "ov-tmp/e/n/example.nobackup.DAT";
    const char *backup = "ov-tmp/e/n/example.nobackup.DAT-BAK";
    struct overview_group stats = {0, 0, 0, NF_FLAG_OK};
    struct overview_data article = {0};
    struct overview_expire expire = {0};
    struct overview *overview;
    struct group_index *index;
    struct group_entry *entry;
    ARTNUM low;
    TOKEN found;
    int calls = 0;

    innconf->groupbaseexpiry = false;
    innconf->extraoverviewadvertised = vector_new();
    innconf->extraoverviewhidden = vector_new();
    overview = overview_open(OV_READ | OV_WRITE);
    article.token = token;
    article.overview =
        "Subject\tAuthor\tDate\t<example-3@example.com>\t\t100\t2";
    article.overlen = strlen(article.overview);
    if (overview == NULL || !overview_group_add(overview, group, &stats)
        || !overview_add_xref(overview, "example.nobackup:1", &article)
        || !overview_add_xref(overview, "example.nobackup:2", &article))
        die("Cannot create group without backup");
    expire.has_token = retain_second;
    expire.cookie = &calls;
    remove_old_data = dat;
    fail_install = fail_remove_data = true;
    ok(n++, !overview_expire(overview, group, &low, &expire));
    fail_install = fail_remove_data = false;
    remove_old_data = NULL;
    overview_close(overview);
    ok(n++, access(backup, F_OK) < 0 && errno == ENOENT);
    index = tdx_index_open(true);
    entry = tdx_index_entry(index, group);
    if (entry == NULL || !tdx_index_rebuild_start(index, entry))
        die("Cannot lock group without backup");
    ok(n++, entry->indexinode == TDX_REPAIR_INODE);

    /* A repair that cannot remove a stale record must keep the marker. */
    fail_repair = true;
    tdx_data_audit(group, entry, true);
    fail_repair = false;
    tdx_index_rebuild_abort(index, entry);
    overview = overview_open(OV_READ);
    if (overview == NULL)
        die("Cannot open group without backup");
    ok(n++, entry->indexinode == TDX_REPAIR_INODE
                && !overview_token(overview, group, 1, &found));
    overview_close(overview);
    if (!tdx_index_rebuild_start(index, entry))
        die("Cannot lock group without backup");

    repair_seen = false;
    repair_inode = &entry->indexinode;
    tdx_data_audit(group, entry, true);
    repair_inode = NULL;
    ok(n++, repair_seen && repair_inode_seen == TDX_REPAIR_INODE
                && entry->indexinode != TDX_REPAIR_INODE);
    tdx_index_rebuild_abort(index, entry);
    tdx_index_close(index);
    overview = overview_open(OV_READ | OV_WRITE);
    if (overview == NULL)
        die("Cannot reopen group without backup");
    ok(n++, !overview_token(overview, group, 1, &found));
    ok(n++, !overview_token(overview, group, 2, &found));
    ok(n++, overview_add_xref(overview, "example.nobackup:3", &article));
    ok(n++, overview_token(overview, group, 3, &found));
    overview_close(overview);
    vector_free(innconf->extraoverviewadvertised);
    vector_free(innconf->extraoverviewhidden);
}

/* Once a repack has renamed its new index into place, the group must keep
   the new base and inode even if reopening that index fails. */
static void
test_repack_reopen(int n, TOKEN token)
{
    const char *group = "example.repack";
    const char *idx = "ov-tmp/e/r/example.repack.IDX";
    struct overview_group stats = {0, 0, 0, NF_FLAG_OK};
    struct overview_data article = {0};
    struct overview *overview;
    struct group_index *index;
    struct group_entry *entry;
    struct stat st;
    TOKEN found;

    article.token = token;
    article.overview = "Subject\tAuthor\tDate\t<repack@example.com>\t\t100\t2";
    article.overlen = strlen(article.overview);
    overview = overview_open(OV_READ | OV_WRITE);
    if (overview == NULL || !overview_group_add(overview, group, &stats)
        || !overview_add_xref(overview, "example.repack:500", &article))
        die("Cannot create group %s", group);

    /* Article 300 is below the base of 372, so its add repacks the index. */
    fail_index_open = 1;
    ok(n++, !overview_add_xref(overview, "example.repack:300", &article));
    fail_index_open = 0;
    index = tdx_index_open(true);
    entry = index == NULL ? NULL : tdx_index_entry(index, group);
    ok(n++, entry != NULL && stat(idx, &st) == 0 && entry->base == 172
                && entry->indexinode == st.st_ino);
    if (index != NULL)
        tdx_index_close(index);
    ok(n++, overview_add_xref(overview, "example.repack:300", &article));
    overview_close(overview);
    overview = overview_open(OV_READ);
    if (overview == NULL)
        die("Cannot reopen group %s", group);
    ok(n++, overview_token(overview, group, 300, &found)
                && overview_token(overview, group, 500, &found));
    overview_close(overview);
}

/* Refuse to create a group without the header lock.  On retry, a group
   added by another process after tdx_index_add looks it up, but
   before it takes the index lock, must not be added a second time. */
static void
test_create_lock(int n)
{
    const char *group = "example.race";
    struct group_index *index;

    index = tdx_index_open(true);
    racing_index = tdx_index_open(true);
    if (index == NULL || racing_index == NULL)
        die("Cannot open group.index twice");
    fail_header_lock = true;
    ok(n++, !tdx_index_add(index, group, 0, 0, NF_FLAG_OK_STRING)
                && tdx_index_entry(index, group) == NULL);
    fail_header_lock = false;
    racing_group = group;
    ok(n++, tdx_index_add(index, group, 0, 0, NF_FLAG_OK_STRING)
                && racing_group == NULL);
    ok(n++, tdx_index_delete(index, group)
                && tdx_index_entry(index, group) == NULL);
    tdx_index_close(racing_index);
    racing_index = NULL;
    tdx_index_close(index);
}

/* A second writer can set the base of an empty group without changing
   the index inode.  The first writer must use that base on its next add. */
static void
test_cached_base(int n, TOKEN token)
{
    const char *group = "example.base";
    struct group_index *index;
    struct group_entry *entry;
    struct group_data *first, *second;
    struct article article = {0};
    struct overview *overview;
    TOKEN found;

    index = tdx_index_open(true);
    if (index == NULL || !tdx_index_add(index, group, 0, 0, NF_FLAG_OK_STRING))
        die("Cannot create group %s", group);
    entry = tdx_index_entry(index, group);
    first = tdx_data_open(index, group, entry);
    second = tdx_data_open(index, group, entry);
    if (first == NULL || second == NULL)
        die("Cannot open group %s twice", group);
    article.token = token;
    article.number = 200;
    article.overview =
        "200\tSubject\tAuthor\tDate\t<a@example.com>\t\t100\t2\r\n";
    article.overlen = strlen(article.overview);
    if (!tdx_data_add(index, entry, second, &article))
        die("Cannot set the base of %s", group);
    tdx_data_close(second);
    article.number = 300;
    article.overview =
        "300\tSubject\tAuthor\tDate\t<b@example.com>\t\t100\t2\r\n";
    article.overlen = strlen(article.overview);
    ok(n++, tdx_data_add(index, entry, first, &article));
    tdx_data_close(first);
    tdx_index_close(index);

    overview = overview_open(OV_READ);
    if (overview == NULL)
        die("Cannot reopen group %s", group);
    ok(n++, overview_token(overview, group, 200, &found)
                && overview_token(overview, group, 300, &found));
    overview_close(overview);
}

/* Removing and recreating a group after an interrupted install must not
   leave a backup that prevents creation of its new DAT. */
static void
test_delete_backup(int n, TOKEN token)
{
    const char *group = "example.deleted";
    const char *dat = "ov-tmp/e/d/example.deleted.DAT";
    const char *backup = "ov-tmp/e/d/example.deleted.DAT-BAK";
    struct overview_group stats = {0, 0, 0, NF_FLAG_OK};
    struct overview_data article = {0};
    struct overview *overview;
    TOKEN found;

    article.token = token;
    article.overview =
        "Subject\tAuthor\tDate\t<deleted@example.com>\t\t100\t2";
    article.overlen = strlen(article.overview);
    overview = overview_open(OV_READ | OV_WRITE);
    if (overview == NULL || !overview_group_add(overview, group, &stats)
        || !overview_add_xref(overview, "example.deleted:200", &article))
        die("Cannot create group %s", group);
    overview_close(overview);
    if (rename(dat, backup) < 0)
        sysdie("Cannot save old DAT for %s", group);
    overview = overview_open(OV_READ | OV_WRITE);
    if (overview == NULL)
        die("Cannot reopen overview");
    ok(n++, overview_group_delete(overview, group));
    ok(n++, access(backup, F_OK) < 0 && errno == ENOENT);
    ok(n++,
       overview_group_add(overview, group, &stats) && access(dat, F_OK) == 0);
    ok(n++, overview_add_xref(overview, "example.deleted:201", &article));
    overview_close(overview);
    overview = overview_open(OV_READ);
    if (overview == NULL)
        die("Cannot reopen group %s", group);
    ok(n++, overview_token(overview, group, 201, &found));
    overview_close(overview);
}

/* The regular files fit but the backup name exceeds the directory's
   component limit by one byte. */
static void
test_long_group(int n, TOKEN token)
{
    struct overview_group stats = {0, 0, 0, NF_FLAG_OK};
    struct overview_data article = {0};
    struct overview *overview;
    struct group_index *index;
    struct group_entry *entry;
    char group[NNTP_MAXLEN_ARG + 1];
    long length;
    int i;
    TOKEN found;

    length = pathconf(innconf->pathoverview, _PC_NAME_MAX);
    length -= (long) strlen(".DAT-BAK") - 1;
    if (length <= 0 || length > NNTP_MAXLEN_ARG) {
        skip_block(n, 6, "no suitable file name limit for a long group");
        return;
    }
    memset(group, 'a', length);
    group[length] = '\0';
    article.number = 1;
    article.token = token;
    article.overview = "Subject\tAuthor\tDate\t<long@example.com>\t\t100\t2";
    article.overlen = strlen(article.overview);

    warning_count = 0;
    message_handlers_warn(1, count_warning);
    overview = overview_open(OV_READ | OV_WRITE);
    if (overview == NULL)
        die("Cannot open overview");
    ok(n++, overview_group_add(overview, group, &stats) && warning_count == 0);
    warning_count = 0;
    ok(n++, overview_add(overview, group, &article) && warning_count == 0);
    overview_close(overview);
    for (i = 0; i < 2; i++) {
        innconf->tradindexedmmap = i == 0;
        warning_count = 0;
        overview = overview_open(OV_READ);
        ok(n++, overview != NULL && overview_token(overview, group, 1, &found)
                    && warning_count == 0);
        overview_close(overview);
    }
    innconf->tradindexedmmap = true;

    index = tdx_index_open(true);
    if (index == NULL)
        die("Cannot open group index");
    entry = tdx_index_entry(index, group);
    if (entry == NULL || !tdx_index_rebuild_start(index, entry))
        die("Cannot lock long group");
    warning_count = 0;
    tdx_data_audit(group, entry, true);
    ok(n++, warning_count == 0 && entry->count == 1);
    tdx_index_rebuild_abort(index, entry);
    warning_count = 0;
    ok(n++, tdx_index_delete(index, group) && warning_count == 0);
    tdx_index_close(index);
    message_handlers_warn(1, message_log_stderr);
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

    /* Seven group/article pairs, four inserts, the count, eighteen
       cancellation checks, seventeen expiration checks, twenty-one
       reader and rebuild checks, eight interrupted installation checks, one
       allocation check, twenty creation checks, three checks of a zero
       inode, twelve rollback checks, nine rollbacks without a backup, four
       repack checks, three creation lock checks, two cached base checks,
       thirty-four interrupted rebuild recovery checks, five backup
       deletion checks, four reader checks during a rebuild, six long
       group name checks and two rebuilt line checks. */
    test_init(7 * 4 + 4 + 5 + 16 + 17 + 21 + 8 + 1 + 20 + 3 + 12 + 9 + 4 + 3
              + 2 + 34 + 5 + 4 + 6 + 2);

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
    test_cancel_after_expire(n, token, trash);
    test_reader(n + 16, token);
    test_rebuild_failure(n + 19, token);
    test_interrupted_install(n + 37, token);
    test_create_failure(n + 45, token);
    test_zero_inode(n + 65, token);
    test_rollback_failure(n + 68, token);
    test_rollback_without_backup(n + 80, token);
    test_repack_reopen(n + 89, token);
    test_create_lock(n + 93);
    test_cached_base(n + 96, token);
    test_recover_install(n + 98, token, false);
    test_recover_install(n + 115, token, true);
    test_delete_backup(n + 132, token);
    test_reader_during_rebuild(n + 137, token);
    test_long_group(n + 141, token);
    /* This test closes the legacy API and frees shared expiration state. */
    test_expire(n + 147, token, trash);
    n += 147 + 17;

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
              (unsigned long) strlen(two_xref) - 3);
    ok_string(n++, expected, overdata->data);
    free(expected);

    /* Count 14 header bytes, the two-byte separator and seven body bytes.
       Neither the four stuffing dots nor the terminator count. */
    overdata = overview_build(6, dotted, strlen(dotted), NULL, overdata);
    buffer_append(overdata, "", 1);
    ok_string(n++, "6\t\t\t\t\t\t23\t\r\n", overdata->data);
    buffer_free(overdata);
    vector_free(extra);

    if (system("/bin/rm -rf ov-tmp spool") < 0)
        sysdie("Cannot rm ov-tmp spool");
    return 0;
}
