/* Keep recovery files in the test's temporary home directory. */

#include "portable/system.h"

#include <pwd.h>

struct passwd *inews_test_getpwuid(uid_t);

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
