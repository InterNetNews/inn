/*  Test suite for CAF file layout, cleaning and cancellation.
**
**  Written by Kevin Bowling in 2026.
*/

#define LIBTEST_NEW_FORMAT 1

#include "portable/system.h"

#include "portable/socket.h"
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <sys/wait.h>

#include "inn/innconf.h"
#include "inn/libinn.h"
#include "inn/storage.h"
#include "tap/basic.h"
#include "tap/messages.h"

#define CAF_INNARDS 1
#include "../../storage/timecaf/caf.h"

extern int CAFClean(char *, int, double);


static CAFHEADER
test_header(void)
{
    CAFHEADER head;

    memset(&head, 0, sizeof(head));
    memcpy(head.Magic, CAF_MAGIC, CAF_MAGIC_LEN);
    head.Low = 1;
    head.High = 1;
    head.NumSlots = 10;
    head.BlockSize = CAF_DEFAULT_BLOCKSIZE;
    head.FreeZoneIndexSize = head.BlockSize - sizeof(CAFHEADER);
    head.FreeZoneTabSize =
        head.FreeZoneIndexSize + head.BlockSize * head.FreeZoneIndexSize * 8;
    head.StartDataBlock =
        CAFRoundOffsetUp(sizeof(CAFHEADER) + head.FreeZoneTabSize
                             + head.NumSlots * sizeof(CAFTOCENT),
                         head.BlockSize);
    return head;
}


static void
write_test_file(const char *path, const CAFHEADER *head,
                const CAFTOCENT *entry, off_t length)
{
    int fd;

    fd = open(path, O_CREAT | O_TRUNC | O_RDWR, 0600);
    if (fd < 0)
        sysbail("cannot create %s", path);
    if (xwrite(fd, head, sizeof(*head)) != (ssize_t) sizeof(*head))
        sysbail("cannot write CAF header");
    if (entry != NULL) {
        if (lseek(fd, sizeof(*head) + head->FreeZoneTabSize, SEEK_SET) < 0)
            sysbail("cannot seek to CAF TOC");
        if (xwrite(fd, entry, sizeof(*entry)) != (ssize_t) sizeof(*entry))
            sysbail("cannot write CAF TOC entry");
    }
    if (ftruncate(fd, length) < 0)
        sysbail("cannot set CAF test file size");
    close(fd);
}


/* A fixed arrival time puts all articles in 0000.CF. */
static TOKEN
try_store_article(char *data)
{
    struct iovec iov = {data, strlen(data)};
    ARTHANDLE article = ARTHANDLE_INITIALIZER;

    article.type = TOKEN_EMPTY;
    article.arrived = 1;
    article.data = data;
    article.len = iov.iov_len;
    article.iov = &iov;
    article.iovcnt = 1;
    article.groups = (char *) "test.caf";
    article.groupslen = strlen(article.groups);
    return SMstore(article);
}

static TOKEN
store_article(char *data)
{
    TOKEN token = try_store_article(data);

    if (token.type == TOKEN_EMPTY)
        bail("cannot store article: %s", SMerrorstr);
    return token;
}

static void
check_clean_failure(const char *path, bool duplicate)
{
    char first[] = "Message-ID: <one@test.caf>\r\n\r\nFirst\r\n.\r\n";
    char second[] = "Message-ID: <two@test.caf>\r\n\r\nSecond\r\n.\r\n";
    TOKEN cancelled = store_article(first);
    TOKEN keep = store_article(second);
    ARTHANDLE *article;
    char *tmp;
    bool flushed;

    /* Block the cleaner's temporary file even when running as root.
       The CAF file itself is still writable. */
    xasprintf(&tmp, "%s.%lu", path, (unsigned long) getpid());
    if (mkdir(tmp, 0700) < 0)
        sysbail("cannot create %s", tmp);
    if (!SMcancel(cancelled) || (duplicate && !SMcancel(cancelled)))
        bail("cannot queue cancellation");
    errors_capture();
    flushed = SMflushcacheddata(SM_CANCELLEDART);
    errors_uncapture();
    ok(flushed && errors != NULL && strstr(errors, "cannot clean") != NULL
           && strstr(errors, path) != NULL
           && strstr(errors, "cannot cancel") == NULL,
       "%s cancellation succeeds and reports the cleaning error",
       duplicate ? "duplicate" : "single");
    free(errors);
    errors = NULL;

    article = SMretrieve(cancelled, RETR_ALL);
    ok(article == NULL && SMerrno == SMERR_NOENT, "cancelled article is gone");
    if (article != NULL)
        SMfreearticle(article);
    article = SMretrieve(keep, RETR_ALL);
    ok(article != NULL && article->len == sizeof(second) - 1
           && memcmp(article->data, second, article->len) == 0,
       "other article is intact");
    if (article != NULL)
        SMfreearticle(article);
    if (rmdir(tmp) < 0 || unlink(path) < 0)
        sysbail("cannot remove test files");
    free(tmp);
}

/* A process never conflicts with its own locks.  Try the lock from a
   child and optionally have it expire an article and clean the file. */
static bool
can_expire(const char *path, const TOKEN *cancel)
{
    pid_t child;
    int fd, status;

    child = fork();
    if (child < 0)
        sysbail("cannot fork");
    alarm(10);
    if (child == 0) {
        fd = open(path, O_RDWR);
        if (fd < 0)
            _exit(2);
        if (!inn_lock_file(fd, INN_LOCK_WRITE, false))
            _exit((errno == EACCES || errno == EAGAIN) ? 1 : 2);
        close(fd);
        if (cancel != NULL
            && (!SMcancel(*cancel) || !SMflushcacheddata(SM_CANCELLEDART)))
            _exit(2);
        _exit(0);
    }
    if (waitpid(child, &status, 0) != child)
        sysbail("cannot wait for child");
    alarm(0);
    if (!WIFEXITED(status) || WEXITSTATUS(status) > 1)
        bail("cannot test expiration of %s", path);
    return WEXITSTATUS(status) == 0;
}

/* The writer may have to wait for an overview lock as soon as SMstore
   returns.  Expiration must be able to lock the CAF file by then. */
static void
check_writer_lock(const char *path)
{
    char first[] = "Message-ID: <one@test.caf>\r\n\r\nFirst\r\n.\r\n";
    char second[] = "Message-ID: <two@test.caf>\r\n\r\nSecond\r\n.\r\n";
    char third[] = "Message-ID: <three@test.caf>\r\n\r\nThird\r\n.\r\n";
    TOKEN expired, kept, added;
    ARTHANDLE *article;

    expired = store_article(first);
    ok(can_expire(path, NULL), "a new CAF file is unlocked after a store");
    kept = store_article(second);
    ok(can_expire(path, &expired), "a reused CAF file can be cleaned");

    /* Cleaning replaced the file.  The next write must go to the new one
       even though the writer still has the old one open. */
    added = store_article(third);
    ok(SMflushcacheddata(SM_ALL), "flush after writing to the cleaned file");
    article = SMretrieve(expired, RETR_ALL);
    ok(article == NULL && SMerrno == SMERR_NOENT, "expired article is gone");
    if (article != NULL)
        SMfreearticle(article);
    article = SMretrieve(kept, RETR_ALL);
    ok(article != NULL && article->len == sizeof(second) - 1
           && memcmp(article->data, second, article->len) == 0,
       "cleaning preserves the second article");
    if (article != NULL)
        SMfreearticle(article);
    article = SMretrieve(added, RETR_ALL);
    ok(article != NULL && article->len == sizeof(third) - 1
           && memcmp(article->data, third, article->len) == 0,
       "the third article is stored in the cleaned file");
    if (article != NULL)
        SMfreearticle(article);
    if (unlink(path) < 0)
        sysbail("cannot remove %s", path);
}

/* Use the same arrival time across file removal and recreation. */
static void
check_numbering(const char *path)
{
    const char *high = "timecaf-00/00/high";
    char first[] = "Message-ID: <one@test.caf>\r\n\r\nFirst\r\n.\r\n";
    char second[] = "Message-ID: <two@test.caf>\r\n\r\nSecond\r\n.\r\n";
    TOKEN old, current;
    ARTHANDLE *article;
    uint32_t value;
    int fd;

    if (unlink(high) < 0)
        sysbail("cannot remove the high water mark file");
    old = store_article(first);
    fd = open(high, O_RDONLY);
    ok(fd >= 0 && pread(fd, &value, sizeof(value), 0) == sizeof(value)
           && ntohl(value) == 1,
       "creating a CAF file writes its initial high water mark");
    if (fd >= 0)
        close(fd);
    ok(can_expire(path, &old) && access(path, F_OK) < 0 && errno == ENOENT,
       "cleaning removes the empty CAF file");
    current = store_article(second);
    ok(memcmp(old.token, current.token, sizeof(old.token)) != 0,
       "numbering continues when the CAF file is recreated");
    article = SMretrieve(old, RETR_ALL);
    ok(article == NULL && SMerrno == SMERR_NOENT, "old number stays unused");
    if (article != NULL)
        SMfreearticle(article);
    ok(SMcancel(old) && SMflushcacheddata(SM_ALL),
       "repeating the old cancellation succeeds");
    article = SMretrieve(current, RETR_ALL);
    ok(article != NULL && article->len == sizeof(second) - 1
           && memcmp(article->data, second, article->len) == 0,
       "the new article is intact");
    if (article != NULL)
        SMfreearticle(article);
    if (!SMcancel(current) || !SMflushcacheddata(SM_ALL))
        bail("cannot clean the test file");
}

/* Check both the warning and the diagnostic returned to innd. */
static void
check_high_error(const char *high, const char *reason)
{
    char data[] = "Message-ID: <error@test.caf>\r\n\r\nTest\r\n.\r\n";
    TOKEN token;

    errors_capture();
    token = try_store_article(data);
    errors_uncapture();
    ok(token.type == TOKEN_EMPTY && errors != NULL
           && strstr(errors, high) != NULL && SMerrorstr != NULL
           && strstr(SMerrorstr, high) != NULL
           && strstr(SMerrorstr, reason) != NULL,
       "store reports %s for %s", reason, high);
    free(errors);
    errors = NULL;
}

/* An existing spool may have no high water marks yet. */
static void
check_high_water(char *path, char *next)
{
    const char *high = "timecaf-00/00/high";
    char data[] = "Message-ID: <last@test.caf>\r\n\r\nLast\r\n.\r\n";
    CAFHEADER head = test_header();
    CAFTOCENT entry = {0};
    ARTNUM art = 0;
    TOKEN last;
    ARTHANDLE *article;
    int fd;

    if ((unlink(high) < 0 && errno != ENOENT) || mkdir(high, 0700) < 0)
        sysbail("cannot block the high water mark file");
    check_high_error(high, "cannot open");
    head.Low = head.High = UINT32_MAX - 1;
    write_test_file(path, &head, &entry, head.StartDataBlock);
    ok(CAFClean(path, 0, 10.0) < 0 && access(path, F_OK) == 0,
       "cleaning keeps the CAF if it cannot save the high water mark");
    if (rmdir(high) < 0)
        sysbail("cannot unblock the high water mark file");
    ok(CAFClean(path, 0, 10.0) == 0 && access(path, F_OK) < 0
           && errno == ENOENT,
       "cleaning creates the missing high water mark file");
    last = store_article(data);
    article = SMretrieve(last, RETR_ALL);
    ok(article != NULL && article->len == sizeof(data) - 1
           && memcmp(article->data, data, article->len) == 0,
       "the last representable article number round-trips");
    if (article != NULL)
        SMfreearticle(article);
    if (!SMflushcacheddata(SM_ALL))
        bail("cannot flush the last article");
    fd = CAFOpenArtWrite(path, &art, true, 1);
    ok(fd < 0 && caf_error == CAF_ERR_ARTWONTFIT,
       "a full sequence does not wrap");
    if (fd >= 0)
        close(fd);
    if (!SMcancel(last) || !SMflushcacheddata(SM_ALL))
        bail("cannot clean the last article");
    art = 0;
    fd = CAFOpenArtWrite(path, &art, true, 1);
    ok(fd < 0 && caf_error == CAF_ERR_ARTWONTFIT && access(path, F_OK) < 0
           && errno == ENOENT,
       "an exhausted sequence stays exhausted after cleaning");
    if (fd >= 0) {
        close(fd);
        unlink(path);
    }
    art = 0;
    fd = CAFOpenArtWrite(next, &art, true, 1);
    ok(fd >= 0 && art == 2, "each CAF file has its own high water mark");
    if (fd >= 0) {
        close(fd);
        unlink(next);
    }
    fd = open(high, O_WRONLY | O_CREAT, 0600);
    if (fd < 0 || ftruncate(fd, 1) < 0 || close(fd) < 0)
        sysbail("cannot truncate the high water mark file");
    art = 0;
    fd = CAFOpenArtWrite(path, &art, true, 1);
    ok(fd < 0 && caf_error == CAF_ERR_BADFILE,
       "a partial high water mark prevents creation");
    if (fd >= 0) {
        close(fd);
        unlink(path);
    }
    check_high_error(high, "incomplete high water mark");
    if (unlink(high) < 0)
        sysbail("cannot remove the high water mark file");
}

/* Use the storage API to flush article 1 in a known CAF file. */
static void
check_cancels(void)
{
    char dir[] = "caf-cancel-XXXXXX";
    char path[] = "timecaf-00/00/0000.CF";
    char next[] = "timecaf-00/00/0001.CF";
    struct stat st;
    TOKEN token = TextToToken("@040000000000000100000000000000000000@");
    TOKEN other = TextToToken("@040000000001000100000000000000000000@");
    CAFHEADER head = test_header();
    CAFTOCENT entry;
    bool value = true;
    FILE *config;

    if (mkdtemp(dir) == NULL || chdir(dir) < 0 || mkdir("timecaf-00", 0700) < 0
        || mkdir("timecaf-00/00", 0700) < 0)
        sysbail("cannot create test spool");
    config = fopen("storage.conf", "w");
    if (config == NULL
        || fputs("method timecaf {\n newsgroups: *\n class: 0\n}\n", config)
               == EOF
        || fclose(config) != 0)
        sysbail("cannot write storage.conf");
    innconf = xcalloc(1, sizeof(*innconf));
    innconf->pathetc = xstrdup(".");
    innconf->patharticles = xstrdup(".");
    if (!SMsetup(SM_RDWR, &value) || !SMinit())
        bail("cannot initialize storage");

    check_clean_failure(path, false);
    check_clean_failure(path, true);
    check_writer_lock(path);
    check_numbering(path);
    check_high_water(path, next);

    errors_capture();
    ok(SMcancel(token) && SMflushcacheddata(SM_CANCELLEDART) && errors == NULL,
       "a missing CAF file needs no cancellation");
    memset(&entry, 0, sizeof(entry));
    write_test_file(path, &head, &entry, head.StartDataBlock);
    ok(SMcancel(token) && SMflushcacheddata(SM_ALL) && errors == NULL,
       "an already cancelled article needs no cancellation");

    head.FreeZoneIndexSize--;
    write_test_file(path, &head, &entry, head.StartDataBlock);
    ok(SMcancel(token) && SMflushcacheddata(SM_HEAD) && errors == NULL,
       "flushing headers leaves cancels queued");
    ok(!SMflushcacheddata(SM_CANCELLEDART) && errors != NULL
           && strstr(errors, "cannot cancel") != NULL
           && SMerrno == SMERR_INTERNAL,
       "flushing cancels reports a damaged CAF file");
    errors_capture();
    ok(SMflushcacheddata(SM_ALL) && errors == NULL,
       "the failed batch was cleared");

    /* Switching files flushes the old batch.  Even if it failed, the
       next article must still be queued for cancellation. */
    head = test_header();
    entry.Offset = head.StartDataBlock;
    entry.Size = 1;
    write_test_file(next, &head, &entry, head.StartDataBlock + head.BlockSize);
    if (CAFStatArticle(next, 1, &st) < 0)
        bail("cannot find the test article");
    ok(SMcancel(token) && SMcancel(other) && errors != NULL,
       "switching files reports the previous batch's failure");
    errors_capture();
    ok(SMflushcacheddata(SM_HEAD), "flushing headers ignores cancel errors");
    ok(!SMflushcacheddata(SM_ALL) && errors == NULL,
       "the next cancellation flush reports the earlier failure once");
    ok(CAFStatArticle(next, 1, &st) < 0 && caf_error == CAF_ERR_ARTNOTHERE,
       "the next batch removes its article");
    ok(SMflushcacheddata(SM_CANCELLEDART), "a later flush starts clean");
    unlink(next);

    if (unlink(path) < 0 || mkdir(path, 0700) < 0)
        sysbail("cannot replace CAF file with a directory");
    ok(SMcancel(token) && !SMflushcacheddata(SM_ALL) && errors != NULL,
       "flushing all cached data reports an open error");
    errors_capture();
    if (!SMcancel(token))
        bail("cannot queue cancel");
    SMshutdown();
    ok(errors != NULL, "shutdown reports a failed cancellation");
    errors_uncapture();
    free(errors);
    errors = NULL;
    innconf_free(innconf);
    innconf = NULL;
    if (rmdir(path) < 0
        || (unlink("timecaf-00/00/high") < 0 && errno != ENOENT)
        || rmdir("timecaf-00/00") < 0 || rmdir("timecaf-00") < 0
        || unlink("storage.conf") < 0 || chdir("..") < 0 || rmdir(dir) < 0)
        sysbail("cannot remove test spool");
}


int
main(void)
{
    static char path[] = "caf-test";
    CAFHEADER head, read_head;
    CAFBITMAP *bitmap;
    CAFTOCENT entry, *toc;
    ARTNUM art;
    size_t length, bitmap_size;
    uintmax_t bitmap_bytes;
    off_t bitmap_offset, bitmap_block, bitmap_end;
    unsigned int bitmap_index;
    int error, fd, status;
    char bit = 1;

    plan(64);
    unlink(path);
    memset(&entry, 0, sizeof(entry));

    head = test_header();
    head.High = head.Low + head.NumSlots;
    write_test_file(path, &head, &entry, head.StartDataBlock);
    fd = CAFOpenArtRead(path, head.Low, &length);
    error = caf_error;
    is_int(-1, fd, "reject article lookup with High outside NumSlots");
    is_int(CAF_ERR_BADFILE, error, "invalid article range is a bad file");
    if (fd >= 0)
        close(fd);

    head = test_header();
    head.StartDataBlock = sizeof(CAFHEADER);
    write_test_file(path, &head, &entry,
                    sizeof(CAFHEADER) + sizeof(CAFTOCENT));
    fd = CAFOpenReadTOC(path, &read_head, &toc);
    error = caf_error;
    is_int(-1, fd, "reject a TOC overlapping the data region");
    is_int(CAF_ERR_BADFILE, error, "overlapping TOC is a bad file");
    if (fd >= 0) {
        close(fd);
        free(toc);
    }

    head = test_header();
    head.FreeZoneIndexSize--;
    write_test_file(path, &head, &entry, head.StartDataBlock);
    art = head.Low;
    status = CAFRemoveMultArts(path, 1, &art);
    error = caf_error;
    is_int(-1, status, "cancel rejects inconsistent bitmap metadata");
    is_int(CAF_ERR_BADFILE, error, "invalid cancel metadata is a bad file");

    head = test_header();
    write_test_file(path, &head, NULL, sizeof(CAFHEADER));
    fd = CAFOpenReadTOC(path, &read_head, &toc);
    error = caf_error;
    is_int(-1, fd, "reject a TOC truncated by end of file");
    is_int(CAF_ERR_BADFILE, error, "truncated TOC is a bad file");
    if (fd >= 0) {
        close(fd);
        free(toc);
    }

    head = test_header();
    write_test_file(path, &head, &entry, head.StartDataBlock);
    fd = CAFOpenReadTOC(path, &read_head, &toc);
    ok(fd >= 0, "accept a valid TOC layout");
    ok(fd >= 0 && toc[0].Size == 0, "read the valid TOC entry");
    if (fd >= 0) {
        close(fd);
        free(toc);
    }

    if (SIZE_MAX / head.BlockSize <= UINT_MAX) {
        skip_block(2, "size_t cannot exceed the CAF block count");
    } else {
        fd = open(path, O_RDWR);
        if (fd < 0)
            sysbail("cannot open %s", path);
        art = head.Low;
        status = CAFStartWriteFd(fd, &art, SIZE_MAX);
        error = caf_error;
        is_int(-1, status, "reject an unrepresentable article block count");
        is_int(CAF_ERR_ARTWONTFIT, error,
               "an excessive article size does not wrap its block count");
        if (status >= 0)
            close(status);
    }

    head = test_header();
    head.FreeZoneIndexSize--;
    write_test_file(path, &head, &entry, head.StartDataBlock);
    fd = CAFOpenReadTOC(path, &read_head, &toc);
    error = caf_error;
    is_int(-1, fd, "reject inconsistent free bitmap metadata");
    is_int(CAF_ERR_BADFILE, error, "invalid bitmap layout is a bad file");
    if (fd >= 0) {
        close(fd);
        free(toc);
    }

    head = test_header();
    head.BlockSize = 0;
    write_test_file(path, &head, &entry, head.StartDataBlock);
    fd = CAFOpenReadTOC(path, &read_head, &toc);
    ok(fd >= 0, "accept a legacy zero block size");
    is_int(CAF_DEFAULT_BLOCKSIZE, read_head.BlockSize,
           "normalize a legacy zero block size");
    if (fd >= 0) {
        close(fd);
        free(toc);
    }

    head = test_header();
    entry.Offset = head.StartDataBlock + 100;
    entry.Size = 10;
    write_test_file(path, &head, &entry, head.StartDataBlock);
    status = CAFClean(path, 0, 10.0);
    is_int(0, status, "no-op cleaning tolerates a torn article entry");
    ok(access(path, F_OK) == 0, "no-op cleaning preserves the CAF file");

    memset(&entry, 0, sizeof(entry));
    head = test_header();
    entry.Offset = head.StartDataBlock;
    entry.Size = 1;
    head.Free = 2;
    write_test_file(path, &head, &entry, head.StartDataBlock + 1);
    status = CAFClean(path, 0, 10.0);
    is_int(0, status, "cleaning repairs an inflated free-space counter");
    fd = CAFOpenReadTOC(path, &read_head, &toc);
    ok(fd >= 0 && read_head.Free == 0 && toc[0].Size == 1,
       "repaired CAF retains its article and resets free space");
    if (fd >= 0) {
        close(fd);
        free(toc);
    }

    head = test_header();
    entry.Offset = head.StartDataBlock;
    entry.Size = 1;
    head.StartDataBlock += head.BlockSize;
    write_test_file(path, &head, &entry, head.StartDataBlock - head.BlockSize);
    status = CAFClean(path, 0, 10.0);
    is_int(-1, status, "cleaning rejects a non-empty CAF past EOF");
    ok(access(path, F_OK) == 0, "invalid non-empty CAF is preserved");

    memset(&entry, 0, sizeof(entry));
    head = test_header();
    head.StartDataBlock += head.BlockSize;
    write_test_file(path, &head, &entry, head.StartDataBlock - head.BlockSize);
    status = CAFClean(path, 0, 10.0);
    is_int(0, status, "cleaning removes an empty CAF with a torn boundary");
    ok(access(path, F_OK) < 0, "empty orphan CAF is unlinked");

    /* Exercise a bitmap seek beyond UINT_MAX.  The old unsigned expression
       wrapped this offset back into the header before conversion to off_t. */
    bitmap_size = 65536;
    bitmap_index = 65535;
    bitmap_bytes = ((uintmax_t) bitmap_index + 1) * bitmap_size;
    bitmap_offset = (off_t) bitmap_bytes;
    bitmap_block = (off_t) ((uintmax_t) bitmap_index * bitmap_size);
    bitmap_end = (off_t) (bitmap_bytes + bitmap_size);
    if (bitmap_offset < 0 || bitmap_block < 0 || bitmap_end < 0
        || (uintmax_t) bitmap_offset != bitmap_bytes
        || (uintmax_t) bitmap_end != bitmap_bytes + bitmap_size) {
        skip("off_t cannot represent the bitmap seek test");
    } else {
        fd = open(path, O_CREAT | O_TRUNC | O_RDWR, 0600);
        if (fd < 0 || ftruncate(fd, bitmap_end) < 0
            || lseek(fd, bitmap_offset, SEEK_SET) < 0
            || xwrite(fd, &bit, 1) != 1)
            sysbail("cannot create sparse bitmap seek test");
        bitmap = xcalloc(1, sizeof(*bitmap));
        bitmap->StartDataBlock = 0;
        bitmap->MaxDataBlock = bitmap_block + (off_t) bitmap_size;
        bitmap->BytesPerBMB = bitmap_size;
        bitmap->BlockSize = bitmap_size;
        bitmap->NumBMB = bitmap_index + 1;
        bitmap->Blocks = xcalloc(bitmap->NumBMB, sizeof(*bitmap->Blocks));
        bitmap->Bits = xcalloc(1, 1);
        is_int(1, CAFIsBlockFree(bitmap, fd, bitmap_block),
               "bitmap block seek does not wrap in unsigned arithmetic");
        CAFDisposeBitmap(bitmap);
        close(fd);
    }

    unlink(path);
    check_cancels();
    return 0;
}
