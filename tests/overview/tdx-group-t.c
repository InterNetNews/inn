/*
**  Test suite for tradindexed group index handling.
**
**  Written by Kevin Bowling in 2026.
*/

#define LIBTEST_NEW_FORMAT 1

#include "portable/system.h"

#include <errno.h>
#include <limits.h>
#include <setjmp.h>

#include "inn/history.h"
#include "inn/innconf.h"
#include "inn/messages.h"
#include "inn/overview.h"
#include "inn/vector.h"
#include "tap/basic.h"

#include "../../storage/tradindexed/tdx-private.h"
#include "../../storage/tradindexed/tdx-structure.h"

static jmp_buf rebuild_jump;
static char rebuild_calls[4];
static size_t rebuild_call_count;
static struct group_entry rebuild_entry;
static struct group_data rebuild_data;
static bool test_rollback;
static bool restore_data = true;

int tdx_util_main(int argc, char *argv[]);

static struct group_index *
record_index_open(bool writable UNUSED)
{
    return (struct group_index *) (void *) &rebuild_entry;
}

static struct group_entry *
record_index_entry(struct group_index *index UNUSED, const char *group UNUSED)
{
    return &rebuild_entry;
}

static bool
record_rebuild_lock(struct group_index *index UNUSED,
                    struct group_entry *entry UNUSED)
{
    rebuild_calls[rebuild_call_count++] = 'L';
    return true;
}

static struct group_data *
record_rebuild_data(const char *group UNUSED)
{
    rebuild_calls[rebuild_call_count++] = 'D';
    if (!test_rollback)
        longjmp(rebuild_jump, 1);
    return &rebuild_data;
}

static struct history *
record_history_open(const char *path UNUSED, const char *method UNUSED,
                    int flags UNUSED)
{
    return (struct history *) (void *) &rebuild_entry;
}

static struct vector *
record_extra_fields(bool hidden UNUSED)
{
    return vector_new();
}

static bool
record_rebuild_finish(const char *group UNUSED, bool *restored)
{
    *restored = restore_data;
    rebuild_calls[rebuild_call_count++] = 'F';
    return false;
}

static bool
record_rebuild_abort(struct group_index *index UNUSED,
                     struct group_entry *entry UNUSED)
{
    rebuild_calls[rebuild_call_count++] = 'A';
    return true;
}

static bool
record_index_finish(struct group_index *index UNUSED,
                    struct group_entry *entry UNUSED,
                    struct group_entry *replacement UNUSED)
{
    rebuild_calls[rebuild_call_count++] = 'I';
    longjmp(rebuild_jump, 1);
}

static void record_rebuild_die(const char *format UNUSED, ...)
    __attribute__((__noreturn__));

static void
record_rebuild_die(const char *format UNUSED, ...)
{
    longjmp(rebuild_jump, 1);
}

/* Include the utility so that the test can verify the ordering of calls in
   its otherwise private group_rebuild function. */
#define main                     tdx_util_main
#define die                      record_rebuild_die
#define HISopen                  record_history_open
#define overview_extra_fields    record_extra_fields
#define tdx_data_rebuild_start   record_rebuild_data
#define tdx_data_rebuild_finish  record_rebuild_finish
#define tdx_index_entry          record_index_entry
#define tdx_index_open           record_index_open
#define tdx_index_rebuild_start  record_rebuild_lock
#define tdx_index_rebuild_abort  record_rebuild_abort
#define tdx_index_rebuild_finish record_index_finish
#include "../../storage/tradindexed/tdx-util.c"
#undef main
#undef die
#undef HISopen
#undef overview_extra_fields
#undef tdx_data_rebuild_start
#undef tdx_data_rebuild_finish
#undef tdx_index_entry
#undef tdx_index_open
#undef tdx_index_rebuild_start
#undef tdx_index_rebuild_abort
#undef tdx_index_rebuild_finish

/* A rebuild must lock the group before touching its shared -NEW files. */
static void
test_rebuild_locking(void)
{
    rebuild_call_count = 0;
    rebuild_entry.indexinode = 123;
    test_rollback = false;
    if (setjmp(rebuild_jump) == 0)
        group_rebuild("example.test", ".");
    ok(rebuild_call_count == 2 && rebuild_calls[0] == 'L'
           && rebuild_calls[1] == 'D',
       "group rebuild locks before creating temporary files");
}

/* A failed install must restore the original base and index inode. */
static void
test_rebuild_rollback(void)
{
    char *path, *root;

    innconf = xcalloc(1, sizeof(*innconf));
    innconf->pathhistory = xstrdup(".");
    innconf->hismethod = xstrdup("hisv6");
    root = test_tmpdir();
    path = concatpath(root, "tdx-rebuild-XXXXXX");
    if (mkdtemp(path) == NULL)
        sysbail("cannot create temporary article directory");
    rebuild_entry.base = 72;
    rebuild_entry.indexinode = 123;
    rebuild_data.base = 100;
    rebuild_data.indexinode = 456;
    rebuild_call_count = 0;
    test_rollback = true;
    if (setjmp(rebuild_jump) == 0)
        group_rebuild("example.test", path);
    ok(rebuild_call_count == 4 && rebuild_calls[0] == 'L'
           && rebuild_calls[1] == 'D' && rebuild_calls[2] == 'F'
           && rebuild_calls[3] == 'A' && rebuild_entry.base == 72
           && rebuild_entry.indexinode
                  == (restore_data ? 123 : TDX_REPAIR_INODE),
       restore_data ? "failed group rebuild restores its base and index inode"
                    : "failed rollback disables the group");
    if (rmdir(path) < 0)
        sysbail("cannot remove temporary article directory");
    free(path);
    test_tmpdir_free(root);
    free(innconf->pathhistory);
    free(innconf->hismethod);
    free(innconf);
    innconf = NULL;
}

int
main(void)
{
    uintmax_t bytes;
    off_t size;
    bool valid;
    int count, oerrno;

    bytes = sizeof(struct group_header)
            + ((uintmax_t) INT_MAX + 1) * sizeof(struct group_entry);
    size = (off_t) bytes;
    if (size < 0 || (uintmax_t) size != bytes)
        skip_all("off_t cannot represent the oversized test index");

    plan(8);
    ok(tdx_index_entry_count(sizeof(struct group_header), &count),
       "accept an empty index");
    is_int(0, count, "empty index has no entries");
    errno = 0;
    valid = tdx_index_entry_count(size, &count);
    oerrno = errno;
    ok(!valid, "reject an index with more than INT_MAX entries");
    is_int(EOVERFLOW, oerrno, "oversized entry count sets errno");
    test_rebuild_locking();
    test_rebuild_rollback();
    restore_data = false;
    test_rebuild_rollback();
    test_rollback = false;
    rebuild_call_count = 0;
    if (setjmp(rebuild_jump) == 0)
        group_rebuild("example.test", ".");
    ok(rebuild_call_count == 1 && rebuild_calls[0] == 'L',
       "disabled group rebuild leaves the saved files untouched");
    return 0;
}
