/* Fragment reads from the ident server for response parsing tests. */

#include "portable/system.h"

/* Return a small fragment and plant a stale newline just past its end. */
#define IDENT_TEST_READ_SIZE 13

ssize_t ident_test_read(int, void *, size_t);

ssize_t
ident_test_read(int fd, void *buffer, size_t size)
{
    static bool announced = false;
    size_t total;
    ssize_t status;

    if (!announced) {
        static const char message[] = "ident-test-read: active\n";

        if (write(STDERR_FILENO, message, sizeof(message) - 1) < 0)
            return -1;
        announced = true;
    }
    if (size > IDENT_TEST_READ_SIZE)
        size = IDENT_TEST_READ_SIZE;
    /* Plant stale input just past this fragment.  The parser must search only
       the bytes returned by read, regardless of the previous request text. */
    ((char *) buffer)[size] = '\n';
    for (total = 0; total < size; total += status) {
        status = read(fd, (char *) buffer + total, size - total);
        if (status <= 0)
            return total == 0 ? status : (ssize_t) total;
    }
    return (ssize_t) total;
}
