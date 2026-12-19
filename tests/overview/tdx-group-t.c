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

#include "tap/basic.h"

#include "../../storage/tradindexed/tdx-private.h"
#include "../../storage/tradindexed/tdx-structure.h"

static jmp_buf rebuild_jump;
static char rebuild_calls[2];
static size_t rebuild_call_count;
static struct group_entry rebuild_entry;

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
    longjmp(rebuild_jump, 1);
}

/* Include the utility so that the test can verify the ordering of calls in
   its otherwise private group_rebuild function. */
#define main                    tdx_util_main
#define tdx_data_rebuild_start  record_rebuild_data
#define tdx_index_entry         record_index_entry
#define tdx_index_open          record_index_open
#define tdx_index_rebuild_start record_rebuild_lock
#include "../../storage/tradindexed/tdx-util.c"
#undef main
#undef tdx_data_rebuild_start
#undef tdx_index_entry
#undef tdx_index_open
#undef tdx_index_rebuild_start

/* A rebuild must lock the group before touching its shared -NEW files. */
static void
test_rebuild_locking(void)
{
    rebuild_call_count = 0;
    if (setjmp(rebuild_jump) == 0)
        group_rebuild("example.test", ".");
    ok(rebuild_call_count == 2 && rebuild_calls[0] == 'L'
           && rebuild_calls[1] == 'D',
       "group rebuild locks before creating temporary files");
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

    plan(5);
    ok(tdx_index_entry_count(sizeof(struct group_header), &count),
       "accept an empty index");
    is_int(0, count, "empty index has no entries");
    errno = 0;
    valid = tdx_index_entry_count(size, &count);
    oerrno = errno;
    ok(!valid, "reject an index with more than INT_MAX entries");
    is_int(EOVERFLOW, oerrno, "oversized entry count sets errno");
    test_rebuild_locking();
    return 0;
}
