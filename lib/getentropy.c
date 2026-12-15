/*
**  Replacement for getentropy on systems without it.
*/

#include "portable/system.h"

#include <errno.h>
#include <fcntl.h>

/* POSIX.1-2024 limits a single request to 256 bytes. */
int
getentropy(void *buffer, size_t length)
{
#if !HAVE_ARC4RANDOM_BUF
    unsigned char *p = buffer;
    int fd, error;
    ssize_t n;
#endif

    if (length > 256) {
        errno = EINVAL;
        return -1;
    }
    if (length == 0)
        return 0;

#if HAVE_ARC4RANDOM_BUF
    arc4random_buf(buffer, length);
#else
    do {
        fd = open("/dev/urandom", O_RDONLY);
    } while (fd < 0 && errno == EINTR);
    if (fd < 0)
        return -1;
    while (length > 0) {
        n = read(fd, p, length);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0) {
            error = n < 0 ? errno : EIO;
            close(fd);
            errno = error;
            return -1;
        }
        p += n;
        length -= (size_t) n;
    }
    close(fd);
#endif
    return 0;
}
