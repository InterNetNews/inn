/* Test initialization of the posting backoff directory. */

#define LIBTEST_NEW_FORMAT 1

#include "portable/system.h"

#include <sys/stat.h>

#include "inn/libinn.h"
#include "tap/basic.h"

#include "../../nnrpd/nnrpd.h"

ACCESSGROUP *PERMaccessconf;
bool BACKOFFenabled;
struct client Client;

static unsigned int stat_calls;
static bool fail_new_stat;

/* A failed stat leaves no usable mode.  Clear it to make the old bug
   deterministic, and optionally fail the stat after directory creation. */
static int
backoff_stat(const char *path, struct stat *st)
{
    stat_calls++;
    memset(st, 0, sizeof(*st));
    if (fail_new_stat && stat_calls == 2) {
        errno = EACCES;
        return -1;
    }
    return stat(path, st);
}

#define stat(path, st) backoff_stat(path, st)
#include "backoff-init-code.c"
#undef stat

int
main(void)
{
    ACCESSGROUP access;
    struct stat st;
    char root[] = "backoff-init-XXXXXX";
    char *db;
    FILE *file;

    plan(9);

    if (mkdtemp(root) == NULL)
        sysbail("cannot create temporary directory");
    db = concatpath(root, "db");
    memset(&access, 0, sizeof(access));
    access.backoff_db = db;
    access.backoff_postslow = 1;
    PERMaccessconf = &access;
    strlcpy(Client.host, "localhost", sizeof(Client.host));

    InitBackoffConstants();
    ok(stat(db, &st) == 0 && S_ISDIR(st.st_mode), "missing directory created");
    ok(BACKOFFenabled, "backoff enabled with newly created directory");

    InitBackoffConstants();
    ok(BACKOFFenabled, "backoff enabled with existing directory");

    if (rmdir(db) < 0)
        sysbail("cannot remove %s", db);
    stat_calls = 0;
    fail_new_stat = true;
    InitBackoffConstants();
    ok(!BACKOFFenabled, "backoff disabled when new directory cannot be read");
    ok(stat(db, &st) == 0 && S_ISDIR(st.st_mode), "directory was created");
    fail_new_stat = false;

    if (rmdir(db) < 0)
        sysbail("cannot remove %s", db);
    file = fopen(db, "w");
    if (file == NULL || fclose(file) != 0)
        sysbail("cannot create file %s", db);
    InitBackoffConstants();
    ok(!BACKOFFenabled, "backoff disabled with a regular file");
    if (unlink(db) < 0)
        sysbail("cannot remove file %s", db);

    access.backoff_postslow = 0;
    InitBackoffConstants();
    ok(!BACKOFFenabled, "backoff disabled with zero slow-post interval");
    ok(stat(db, &st) < 0 && errno == ENOENT,
       "disabled backoff creates no directory");

    access.backoff_db = NULL;
    access.backoff_postslow = 1;
    InitBackoffConstants();
    ok(!BACKOFFenabled, "backoff disabled without a directory setting");

    if (rmdir(root) < 0)
        sysbail("cannot remove %s", root);
    free(db);
    return 0;
}
