/*  Test suite for CAF block allocation.
**
**  Written by Kevin Bowling in 2026.
*/

#define LIBTEST_NEW_FORMAT 1

#include "portable/system.h"

#include <fcntl.h>
#include <sys/stat.h>

#include "inn/libinn.h"
#include "tap/basic.h"

#define CAF_INNARDS 1
#include "../../storage/timecaf/caf.h"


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


int
main(void)
{
    static char path[] = "caf-test";
    CAFHEADER head, read_head;
    CAFTOCENT entry;
    ARTNUM art;
    int error, fd, status;

    plan(3);
    unlink(path);
    memset(&entry, 0, sizeof(entry));
    head = test_header();
    head.BlockSize = 0;
    write_test_file(path, &head, &entry, head.StartDataBlock);
    fd = open(path, O_RDONLY);
    if (fd < 0)
        sysbail("cannot open %s", path);
    ok(CAFReadHeader(fd, &read_head) == 0
           && read_head.BlockSize == CAF_DEFAULT_BLOCKSIZE,
       "old headers use the default block size");
    close(fd);

    head = test_header();
    write_test_file(path, &head, &entry, head.StartDataBlock);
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

    unlink(path);
    return 0;
}
