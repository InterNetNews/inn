/* Tests for the DBZ history index. */

#include "portable/system.h"

#include <limits.h>
#include <signal.h>
#ifdef HAVE_SYS_TIME_H
#    include <sys/time.h>
#endif
#include <sys/resource.h>

#include "inn/dbz.h"
#include "inn/libinn.h"
#include "inn/messages.h"
#define LIBTEST_NEW_FORMAT 1
#include "tap/basic.h"

#define NAME    "dbz-test.history"
#define DIRFILE NAME ".dir"

static char orig[4096];

/* Rewrite the .dir file with the table size replaced by tsize. */
static bool
write_dir(const char *tsize)
{
    const char *rest;
    FILE *f;

    rest = strchr(orig + strlen("dbz 6 "), ' ');
    if (rest == NULL)
        return false;
    f = fopen(DIRFILE, "w");
    if (f == NULL)
        return false;
    fprintf(f, "dbz 6 %s%s", tsize, rest);
    return fclose(f) == 0;
}

/* Rewrite the .dir file with only the requested number of lines. */
static bool
write_truncated_dir(size_t lines)
{
    const char *end = orig;
    FILE *f;
    size_t length;

    while (lines-- > 0) {
        end = strchr(end, '\n');
        if (end == NULL)
            return false;
        end++;
    }
    length = (size_t) (end - orig);
    f = fopen(DIRFILE, "w");
    if (f == NULL)
        return false;
    if (fwrite(orig, 1, length, f) != length) {
        fclose(f);
        return false;
    }
    return fclose(f) == 0;
}

/* Remove the test database files (RemoveDBZ is not in libinn). */
static void
remove_db(void)
{
    unlink(NAME ".dir");
    unlink(NAME ".index");
    unlink(NAME ".hash");
    unlink(NAME ".pag");
}

/* Try to open the database with tsize; true if dbzinit accepted it. */
static bool
open_with(const char *tsize)
{
    if (!write_dir(tsize))
        sysbail("cannot rewrite %s", DIRFILE);
    if (!dbzinit(NAME))
        return false;
    dbzclose();
    return true;
}

#ifdef DO_TAGGED_HASH
/* At 16 MiB, DBZ drops the low bit of each offset.  Put a blank line at
   the rounded offset and the record one byte later. */
static void
test_rounded_offset(void)
{
    const long base = 16 * 1024 * 1024;
    HASH key = HashMessageID("<rounded@test.invalid>");
    off_t offset;
    FILE *f;

    f = fopen(NAME, "w");
    if (f == NULL || fseek(f, base - 1, SEEK_SET) != 0
        || fprintf(f, "\n\n[%s]\t12345\n", HashToText(key)) < 0
        || fclose(f) != 0)
        sysbail("cannot create %s", NAME);
    if (!dbzfresh(NAME, 101) || dbzstore(key, base + 1) != DBZSTORE_OK)
        bail("cannot index %s", NAME);
    ok(dbzfetch(key, &offset) && offset == base + 1,
       "find the record after a blank line at a rounded offset");
    dbzclose();
    unlink(NAME);
}
#endif

int
main(void)
{
    char big[64];
    char tsize[64] = "";
    size_t n;
    FILE *f;
    bool status;
    bool reopened;
    dbzoptions opt;
    struct rlimit saved, limit;
    void (*old_handler)(int);

#ifdef DO_TAGGED_HASH
    plan(14);
#else
    plan(12);
#endif
    message_handlers_warn(0);

    /* Both tables from disk, as hisv6 does when opened without HIS_MMAP.  With
       the default mmap of the exists table, mmap itself fails for some of
       these sizes. */
    dbzgetoptions(&opt);
    opt.pag_incore = INCORE_NO;
    opt.exists_incore = INCORE_NO;
    dbzsetoptions(opt);

    remove_db();
    ok(dbzfresh(NAME, 0), "create a DBZ database");
    ok(dbzclose(), "close the DBZ database");

    f = fopen(DIRFILE, "r");
    if (f == NULL)
        sysbail("cannot open %s", DIRFILE);
    n = fread(orig, 1, sizeof(orig) - 1, f);
    fclose(f);
    orig[n] = '\0';
    ok(strncmp(orig, "dbz 6 ", 6) == 0 && sscanf(orig + 6, "%63s", tsize) == 1,
       "read its table size");

    ok(!open_with("0"), "reject a zero table size");
    ok(!open_with("-3"), "reject a negative table size");
    snprintf(big, sizeof(big), "%ld", LONG_MAX);
    ok(!open_with(big), "reject an overflowing table size");
    if (!write_truncated_dir(1))
        sysbail("cannot truncate %s", DIRFILE);
    status = dbzinit(NAME);
    ok(!status, "reject missing usage records");
    if (status)
        dbzclose();
#ifdef DO_TAGGED_HASH
    if (!write_truncated_dir(2))
        sysbail("cannot truncate %s", DIRFILE);
    status = dbzinit(NAME);
    ok(!status, "reject missing tagged-hash usage records");
    if (status)
        dbzclose();
#endif
    ok(open_with(tsize), "accept the original table size");

#ifdef DO_TAGGED_HASH
    test_rounded_offset();
#endif

    /* Even when flushing an in-memory table fails, dbzclose has closed its
     * files and freed the table.  A later open must not reuse that state. */
    opt.pag_incore = INCORE_MEM;
    opt.exists_incore = INCORE_MEM;
    opt.writethrough = false;
    dbzsetoptions(opt);
    ok(dbzfresh(NAME, 0), "create an in-core DBZ database");
    ok(dbzstore(HashMessageID("<entry@test.invalid>"), 256) == DBZSTORE_OK,
       "store in memory");
    if (getrlimit(RLIMIT_FSIZE, &saved) < 0)
        sysbail("cannot get file size limit");
    limit = saved;
    limit.rlim_cur = 0;
    old_handler = signal(SIGXFSZ, SIG_IGN);
    if (old_handler == SIG_ERR)
        sysbail("cannot ignore SIGXFSZ");
    if (setrlimit(RLIMIT_FSIZE, &limit) < 0)
        sysbail("cannot limit file size");
    status = dbzclose();
    if (setrlimit(RLIMIT_FSIZE, &saved) < 0)
        sysbail("cannot restore file size limit");
    if (signal(SIGXFSZ, old_handler) == SIG_ERR)
        sysbail("cannot restore SIGXFSZ handler");
    ok(!status, "report the failed in-core write");
    reopened = dbzfresh(NAME, 0);
    ok(reopened, "reopen after a failed DBZ close");
    if (reopened)
        dbzclose();

    remove_db();
    return 0;
}
