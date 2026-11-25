/* Fragment reads from the ident server for response parsing tests. */

#include "portable/system.h"

/* Stop before the newline left in the reused request buffer at byte 13. */
#define IDENT_TEST_READ_SIZE 13

ssize_t ident_test_read(int, void *, size_t);

ssize_t
ident_test_read(int fd, void *buffer, size_t size)
{
    size_t total;
    ssize_t status;

    if (size > IDENT_TEST_READ_SIZE)
        size = IDENT_TEST_READ_SIZE;
    for (total = 0; total < size; total += status) {
        status = read(fd, (char *) buffer + total, size - total);
        if (status <= 0)
            return total == 0 ? status : (ssize_t) total;
    }
    return (ssize_t) total;
}
