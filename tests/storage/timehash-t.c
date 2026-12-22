/* Check pathname ownership and output errors during delayed removal. */

#define LIBTEST_NEW_FORMAT 1

#include "portable/system.h"

#include "inn/innconf.h"
#include "inn/libinn.h"
#include "tap/basic.h"

static void *allocations[8];
static size_t allocated;
static size_t outstanding;

static void *
track_malloc(size_t size)
{
    void *p;

    if (allocated == ARRAY_SIZE(allocations))
        bail("too many allocations");
    p = bmalloc(size);
    allocations[allocated++] = p;
    outstanding++;
    return p;
}

static void
track_free(void *p)
{
    size_t i;

    for (i = 0; i < allocated; i++) {
        if (p != NULL && allocations[i] == p) {
            allocations[i] = NULL;
            outstanding--;
            break;
        }
    }
    free(p);
}

/* Count allocations in the production backend without a platform-specific
   leak checker.  Keep real stdio and storage-token decoding. */
#undef xmalloc
#define xmalloc(size) track_malloc(size)
#define free          track_free
#include "../../storage/timehash/timehash.c"
#undef free
#undef xmalloc

int
main(void)
{
    static const char expected[] = "spool/time-03/23/45/0007-0167\n"
                                   "spool/time-03/23/45/0007-0167\n"
                                   "spool/time-03/23/45/0007-0167\n"
                                   "spool/time-03/23/45/0007-0167\n";
    struct innconf config = {0};
    TOKEN token;
    FILE *file;
    char output[sizeof(expected)], *path;
    size_t i, length;
    bool success;

    plan(5);
    config.patharticles = bstrdup("spool");
    innconf = &config;
    token = TextToToken("@020301234567000700000000000000000000@");
    file = tmpfile();
    if (file == NULL)
        sysbail("cannot create output stream");
    success = true;
    for (i = 0; i < 4; i++)
        if (!timehash_printfiles(file, token, NULL, 0))
            success = false;
    ok(success, "successful writes report completion");
    rewind(file);
    length = fread(output, 1, sizeof(output) - 1, file);
    output[length] = '\0';
    is_string(expected, output, "each call prints the token's pathname");
    is_int(0, outstanding, "successful writes free their pathnames");
    fclose(file);

    path = test_file_path("data/articles/1");
    file = fopen(path, "r");
    test_file_path_free(path);
    if (file == NULL || setvbuf(file, NULL, _IONBF, 0) != 0)
        sysbail("cannot open read-only stream");
    success = false;
    for (i = 0; i < 4; i++)
        if (timehash_printfiles(file, token, NULL, 0))
            success = true;
    ok(!success, "failed writes report failure");
    is_int(0, outstanding, "failed writes also free their pathnames");
    fclose(file);

    /* Also clean up when running the test against the leaking parent. */
    for (i = 0; i < allocated; i++)
        free(allocations[i]);
    free(config.patharticles);
    innconf = NULL;
    return 0;
}
