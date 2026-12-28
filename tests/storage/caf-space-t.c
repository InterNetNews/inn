/* Test CAF cleaning on a full file system. */

#define LIBTEST_NEW_FORMAT 1

#include "portable/system.h"

#include "inn/libinn.h"
#include "tap/basic.h"
#include "tap/messages.h"

/* Fail one write in the CAF code without filling the test file system. */
static ssize_t test_write(int, const void *, size_t);
static ssize_t test_pwrite(int, const void *, size_t, off_t);

#define xwrite  test_write
#define xpwrite test_pwrite
#include "../../storage/timecaf/caf.c"
#undef xpwrite
#undef xwrite

static char caf_path[] = "0000.CF";
static int bitmap_error;
static int high_error;

static ssize_t
test_write(int fd, const void *buf, size_t size)
{
    /* Only the second-level bitmap is written a full block at a time
       during removal. */
    if (bitmap_error != 0 && size == CAF_DEFAULT_BLOCKSIZE) {
        errno = bitmap_error;
        bitmap_error = 0;
        return -1;
    }
    return xwrite(fd, buf, size);
}

static ssize_t
test_pwrite(int fd, const void *buf, size_t size, off_t offset)
{
    if (high_error != 0) {
        errno = high_error;
        high_error = 0;
        return -1;
    }
    return xpwrite(fd, buf, size, offset);
}

static ARTNUM
store_article(void)
{
    ARTNUM number = 0;
    int fd;

    fd = CAFOpenArtWrite(caf_path, &number, true, 1);
    if (fd < 0 || xwrite(fd, "x", 1) != 1 || CAFFinishArtWrite(fd) < 0
        || close(fd) < 0)
        sysbail("cannot store test article");
    return number;
}

/* Even an old CAF file can be used again with the same arrival time. */
static void
check_high(int error, bool legacy)
{
    ARTNUM old = store_article();
    ARTNUM current;
    CAFHEADER head;
    struct stat st;
    int fd, status;

    fd = open(caf_path, O_RDWR);
    if (fd < 0 || CAFReadHeader(fd, &head) < 0)
        sysbail("cannot read CAF header");
    head.LastCleaned = time(NULL) - 7200;
    if (xpwrite(fd, &head, sizeof(head), 0) < 0 || close(fd) < 0)
        sysbail("cannot backdate CAF file");
    if (legacy && unlink("high") < 0)
        sysbail("cannot remove high water mark file");

    high_error = error;
    errors_capture();
    status = CAFRemoveMultArts(caf_path, 1, &old);
    errors_uncapture();
    ok(high_error == 0 && status == 0 && errors != NULL
           && strstr(errors, "high") != NULL && access(caf_path, F_OK) == 0,
       "failed high water mark write keeps the CAF file (%s)",
       strerror(error));
    free(errors);
    errors = NULL;
    current = store_article();
    ok(current > old && CAFStatArticle(caf_path, old, &st) < 0
           && caf_error == CAF_ERR_ARTNOTHERE,
       "the cancelled number stays unused (%s)", strerror(error));
    if (unlink(caf_path) < 0)
        sysbail("cannot remove test CAF file");
}

static void
check_bitmap(int error, bool leave_article)
{
    ARTNUM old = store_article();
    ARTNUM other = leave_article ? store_article() : 0;
    struct stat st;
    int status;

    bitmap_error = error;
    status = CAFRemoveMultArts(caf_path, 1, &old);
    if (error == EIO) {
        ok(bitmap_error == 0 && status < 0 && caf_error == CAF_ERR_IO
               && caf_errno == EIO,
           "other bitmap write errors are reported");
    } else if (leave_article) {
        ok(bitmap_error == 0 && status == 0
               && CAFStatArticle(caf_path, old, &st) < 0
               && caf_error == CAF_ERR_ARTNOTHERE
               && CAFStatArticle(caf_path, other, &st) == 0,
           "a failed bitmap update preserves the other article (%s)",
           strerror(error));
    } else {
        ok(bitmap_error == 0 && status == 0 && access(caf_path, F_OK) < 0
               && errno == ENOENT,
           "cleaning removes the empty file without a bitmap update (%s)",
           strerror(error));
    }
    if (unlink(caf_path) < 0 && errno != ENOENT)
        sysbail("cannot remove test CAF file");
}

int
main(void)
{
    char dir[] = "caf-space-XXXXXX";

    plan(9);
    if (mkdtemp(dir) == NULL || chdir(dir) < 0)
        sysbail("cannot create test spool");
    check_high(ENOSPC, false);
    check_high(EDQUOT, true);
    check_bitmap(ENOSPC, false);
    check_bitmap(EDQUOT, false);
    check_bitmap(ENOSPC, true);
    check_bitmap(EDQUOT, true);
    check_bitmap(EIO, false);
    if (unlink("high") < 0 || chdir("..") < 0 || rmdir(dir) < 0)
        sysbail("cannot remove test spool");
    return 0;
}
