/* Test the audit and repair of a damaged tradindexed group.index file. */

#define LIBTEST_NEW_FORMAT 1

#include "portable/system.h"

#include "portable/mmap.h"
#include <fcntl.h>
#include <sys/stat.h>

#include "inn/innconf.h"
#include "inn/libinn.h"
#include "inn/messages.h"
#include "tap/basic.h"

#include "../../storage/tradindexed/tdx-private.h"
#include "../../storage/tradindexed/tdx-structure.h"

/* A new index has 1024 entries.  The groups use the first ones, and the
   others are in the free list in ascending order. */
#define TEST_ENTRIES 1024
#define TEST_GROUPS  4

/* The first two groups share a hash chain, where 1 points to 0. */
static char *groups[TEST_GROUPS];

/* A missing group recreated from active would have a high water mark of
   zero.  Give each group a distinct one to check that repair preserves it. */
static const ARTNUM high[TEST_GROUPS] = {10, 20, 30, 40};

/* The current index file, mapped to damage it. */
static struct group_header *header;
static struct group_entry *entries;

static int warnings;

static void __attribute__((__format__(printf, 2, 0)))
count_warning(size_t length UNUSED, const char *format UNUSED,
              va_list args UNUSED, int error UNUSED)
{
    warnings++;
}

/* Return the location of the head of the hash chain of a group. */
static int *
chain(const char *group)
{
    HASH hash = Hash(group, strlen(group));
    unsigned int bucket;

    memcpy(&bucket, &hash, sizeof(bucket));
    return &header->hash[bucket % TDX_HASH_SIZE].recno;
}

/* Create a valid index and the matching active file, and map the index. */
static void
create_index(void)
{
    const size_t size = sizeof(*header) + TEST_ENTRIES * sizeof(*entries);
    struct group_index *index;
    struct stat st;
    FILE *active;
    int fd, i;

    if (header != NULL)
        munmap((void *) header, size);
    if (system("/bin/rm -rf tdx-tmp") != 0 || mkdir("tdx-tmp", 0755) < 0)
        sysbail("cannot create tdx-tmp");
    active = fopen("tdx-tmp/active", "w");
    index = tdx_index_open(true);
    if (active == NULL || index == NULL)
        sysbail("cannot create the active and index files");
    for (i = 0; i < TEST_GROUPS; i++) {
        fprintf(active, "%s %010lu %010lu y\n", groups[i], high[i],
                high[i] + 1);
        if (!tdx_index_add(index, groups[i], high[i] + 1, high[i], "y"))
            bail("cannot add %s", groups[i]);
    }
    tdx_index_close(index);
    if (fclose(active) != 0)
        sysbail("cannot write the active file");

    fd = open("tdx-tmp/group.index", O_RDWR);
    if (fd < 0 || fstat(fd, &st) < 0 || st.st_size != (off_t) size)
        sysbail("cannot open the index file or unexpected size");
    header = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (header == MAP_FAILED)
        sysbail("cannot map the index file");
    close(fd);
    entries = (struct group_entry *) (void *) (header + 1);
}

/* Audit the index and return the number of problems reported. */
static int
audit(bool fix)
{
    warnings = 0;
    message_handlers_warn(1, count_warning);
    tdx_index_audit(fix);
    message_handlers_warn(1, message_log_stderr);
    return warnings;
}

/* Check that the damage is reported, and that after the repair all entries
   are again in their hash chain or in the free list. */
static void
check_repair(const char *damage)
{
    struct group_index *index;
    int i, count, loc;

    ok(audit(false) > 0, "%s: reported", damage);
    audit(true);
    is_int(0, audit(false), "%s: repaired", damage);
    index = tdx_index_open(false);
    if (index == NULL)
        bail("cannot open the index");
    for (count = 0, i = 0; i < TEST_GROUPS; i++) {
        struct group_entry *entry = tdx_index_entry(index, groups[i]);

        if (entry != NULL && entry->high == high[i])
            count++;
    }
    tdx_index_close(index);
    is_int(TEST_GROUPS, count, "%s: all groups retain their high water marks",
           damage);
    count = 0;
    for (loc = header->freelist.recno; loc >= 0 && count <= TEST_ENTRIES;
         loc = entries[loc].next.recno)
        count++;
    is_int(TEST_ENTRIES - TEST_GROUPS, count, "%s: free list is complete",
           damage);
}

/* Damage the last line of the active file, or leave the file empty if
   text is NULL.  The audit must report the damage and leave all groups
   in the index. */
static void
check_active(const char *damage, const char *text)
{
    FILE *active;
    int i, count;

    create_index();
    active = fopen("tdx-tmp/active", "w");
    if (active == NULL)
        sysbail("cannot open the active file");
    if (text != NULL) {
        for (i = 0; i < TEST_GROUPS - 1; i++)
            fprintf(active, "%s %010lu %010lu y\n", groups[i], high[i],
                    high[i] + 1);
        fprintf(active, "%s%s", groups[TEST_GROUPS - 1], text);
    }
    if (fclose(active) != 0)
        sysbail("cannot write the active file");
    is_int(2, audit(true), "%s: reported", damage);
    for (count = 0, i = 0; i < TEST_GROUPS; i++)
        if (entries[i].deleted == 0 && entries[i].high == high[i])
            count++;
    is_int(TEST_GROUPS, count, "%s: no group is removed", damage);
}

int
main(void)
{
    char *text;
    int i;

    innconf = xcalloc(1, sizeof(*innconf));
    innconf->pathdb = xstrdup("tdx-tmp");
    innconf->pathoverview = xstrdup("tdx-tmp");
    innconf->tradindexedmmap = true;

    /* Find a group in the same hash chain as the first one. */
    header = xcalloc(1, sizeof(*header));
    groups[0] = xstrdup("test.0");
    groups[2] = xstrdup("test.2");
    groups[3] = xstrdup("test.3");
    for (i = 4; groups[1] == NULL; i++) {
        xasprintf(&groups[1], "test.%d", i);
        if (chain(groups[1]) != chain(groups[0])) {
            free(groups[1]);
            groups[1] = NULL;
        }
    }
    free(header);
    header = NULL;

    plan(54);

    /* An audit that never ends must fail the test. */
    alarm(60);

    create_index();
    entries[0].next.recno = 1;
    entries[TEST_GROUPS + 1].next.recno = TEST_GROUPS;
    check_repair("loops in a hash chain and in the free list");

    create_index();
    header->freelist.recno = 1;
    check_repair("hash chain in the free list");

    /* The audit walks the chain with the wrong link first.  It must not
       report the entry as unreachable in addition. */
    create_index();
    i = chain(groups[2]) < chain(groups[3]) ? 2 : 3;
    entries[i].next.recno = 5 - i;
    is_int(2, audit(false), "wrong bucket and multiple paths are reported");
    check_repair("group in two hash chains");

    create_index();
    *chain(groups[2]) = -1;
    entries[2].next.recno = header->freelist.recno;
    header->freelist.recno = 2;
    check_repair("group at the head of the free list");

    create_index();
    *chain(groups[2]) = *chain(groups[3]) = -1;
    entries[2].next.recno = 3;
    entries[3].next.recno = entries[TEST_GROUPS].next.recno;
    entries[TEST_GROUPS].next.recno = 2;
    check_repair("two groups inside the free list");

    create_index();
    *chain(groups[2]) = -1;
    entries[2].next.recno = TEST_ENTRIES;
    entries[3].next.recno = 2;
    check_repair("invalid link in the wrong hash chain");

    /* Never-used entries have both a zero hash and a zero delete time.
       They must not be treated as groups belonging to bucket zero. */
    create_index();
    header->hash[0].recno = header->freelist.recno;
    check_repair("free list linked from bucket zero");

    create_index();
    header->hash[0].recno = header->freelist.recno;
    entries[TEST_GROUPS + 1].next.recno = TEST_GROUPS;
    check_repair("free list loop linked from bucket zero");

    create_index();
    header->hash[0].recno = TEST_GROUPS;
    header->freelist.recno = TEST_GROUPS + 1;
    entries[TEST_GROUPS].next.recno = -1;
    check_repair("unused entry only in bucket zero");

    create_index();
    *chain(groups[2]) = header->freelist.recno;
    check_repair("free list linked from another bucket");

    create_index();
    entries[1].flag = 'm';
    is_int(1, audit(false), "audit reports a mismatched group flag");
    is_int('m', entries[1].flag, "audit leaves the group flag alone");
    is_int(1, audit(true), "repair reports the mismatched group flag");
    is_int('y', entries[1].flag, "repair copies the flag from active");
    is_int(0, audit(false), "group flag matches after repair");

    check_active("empty active file", NULL);
    check_active("malformed active line", " 0000000040\n");
    check_active("no newline at the end", " 0000000040 0000000041 y");
    text = xmalloc(1024 * 1024 + 2);
    memset(text, 'x', 1024 * 1024);
    memcpy(text + 1024 * 1024, "\n", 2);
    check_active("active line too long", text);
    free(text);

    if (system("/bin/rm -rf tdx-tmp") != 0)
        sysdiag("cannot remove tdx-tmp");
    return 0;
}
