/* Give inews a temporary home and simulate signature read errors. */

#include "portable/system.h"

#include <pwd.h>

#include "inn/fdflag.h"

struct passwd *inews_test_getpwuid(uid_t);
FILE *inews_test_fopen(const char *, const char *);

struct passwd *
inews_test_getpwuid(uid_t uid)
{
    static struct passwd user;
    struct passwd *pw = getpwuid(uid);
    char *home = getenv("INEWS_TEST_HOME");

    if (pw == NULL || home == NULL)
        return NULL;
    user = *pw;
    user.pw_dir = home;
    return &user;
}

/* Leave the write end open until inews exits.  After any supplied bytes,
   fread gets EAGAIN instead of EOF on the nonblocking pipe. */
FILE *
inews_test_fopen(const char *path, const char *mode)
{
    const char *data = getenv("INEWS_TEST_SIGNATURE");
    int fds[2];
    size_t length;

    if (data == NULL)
        return fopen(path, mode);

    length = strlen(data);
    if (pipe(fds) < 0 || !fdflag_nonblocking(fds[0], true))
        return NULL;
    if (length > 0 && write(fds[1], data, length) != (ssize_t) length)
        return NULL;
    return fdopen(fds[0], mode);
}
