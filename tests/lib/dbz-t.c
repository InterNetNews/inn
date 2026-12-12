/* Test that dbzinit rejects invalid table sizes in the .dir file. */

#include "portable/system.h"

#include <limits.h>

#include "inn/dbz.h"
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

int
main(void)
{
    char big[64];
    char tsize[64] = "";
    size_t n;
    FILE *f;
    bool status;
    dbzoptions opt;

#ifdef DO_TAGGED_HASH
    plan(9);
#else
    plan(8);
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

    remove_db();
    return 0;
}
