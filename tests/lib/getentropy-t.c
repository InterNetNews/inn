/* Tests for the getentropy replacement. */

#define LIBTEST_NEW_FORMAT 1
#include "portable/system.h"

#include <errno.h>
#include <fcntl.h>

#include "tap/basic.h"

/* Exercise the device fallback even when libc provides both functions. */
static int fake_open(const char *, int, ...);
static ssize_t fake_read(int, void *, size_t);
static int fake_close(int);
static int device_getentropy(void *, size_t);

#undef HAVE_ARC4RANDOM_BUF
#define HAVE_ARC4RANDOM_BUF 0
#undef getentropy
#define getentropy device_getentropy
#define open       fake_open
#define read       fake_read
#define close      fake_close
#include "../../lib/getentropy.c"
#undef getentropy
#undef open
#undef read
#undef close

enum failure {
    NONE,
    OPEN_ERROR,
    READ_ERROR,
    EARLY_EOF
};
static enum failure failure;
static unsigned int opens, reads, closes;

static int
fake_open(const char *path, int flags, ...)
{
    if (strcmp(path, "/dev/urandom") != 0 || flags != O_RDONLY)
        bail("unexpected open");
    if (++opens == 1) {
        errno = EINTR;
        return -1;
    }
    if (failure == OPEN_ERROR) {
        errno = EACCES;
        return -1;
    }
    return 42;
}

static ssize_t
fake_read(int fd, void *buf, size_t len)
{
    if (fd != 42)
        bail("unexpected read");
    if (++reads == 1) {
        errno = EINTR;
        return -1;
    }
    if (failure == READ_ERROR) {
        errno = ENXIO;
        return -1;
    }
    if (failure == EARLY_EOF)
        return 0;
    if (len > 5)
        len = 5;
    memset(buf, 0x5a, len);
    return (ssize_t) len;
}

static int
fake_close(int fd)
{
    if (fd != 42)
        bail("unexpected close");
    closes++;
    errno = EBADF;
    return 0;
}

int
main(void)
{
    unsigned char buf[257], expected[256];
    int status, error;

    plan_lazy();
    alarm(10);
    is_int(0, device_getentropy(buf, 0), "zero bytes");
    status = device_getentropy(buf, sizeof(buf));
    error = errno;
    is_int(-1, status, "reject more than 256 bytes");
    is_int(EINVAL, error, "invalid length");
    is_int(0, opens, "neither call opened the device");

    memset(buf, 0, sizeof(buf));
    memset(expected, 0x5a, sizeof(expected));
    is_int(0, device_getentropy(buf, sizeof(expected)),
           "retry interrupted opens, interrupted reads and short reads");
    is_blob(expected, buf, sizeof(expected), "filled all 256 bytes");
    is_int(0, buf[256], "did not overwrite the next byte");
    is_int(1, closes, "closed after success");

    failure = OPEN_ERROR;
    status = device_getentropy(buf, 17);
    error = errno;
    is_int(-1, status, "open failure");
    is_int(EACCES, error, "open error preserved");
    is_int(1, closes, "no close after failed open");

    failure = READ_ERROR;
    status = device_getentropy(buf, 17);
    error = errno;
    is_int(-1, status, "read failure");
    is_int(ENXIO, error, "read error preserved across close");
    is_int(2, closes, "closed after read failure");

    failure = EARLY_EOF;
    status = device_getentropy(buf, 17);
    error = errno;
    is_int(-1, status, "unexpected end of file");
    is_int(EIO, error, "end of file is an I/O error");
    is_int(3, closes, "closed after end of file");
    alarm(0);
    return 0;
}
