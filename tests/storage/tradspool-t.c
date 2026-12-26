/*
**  Test suite for the tradspool storage method.
**
**  Checks the list of files printed for the delayed removal of an article
**  (expireover -z), which is later given to fastrm.
*/

#define LIBTEST_NEW_FORMAT 1

#include "portable/system.h"

#include "inn/libinn.h"
#include "inn/messages.h"
#include "inn/storage.h"
#include "tap/basic.h"

/* Declared in storage/tradspool/tradspool.h, which depends on the internal
   headers of the storage library. */
extern bool tradspool_printfiles(FILE *file, TOKEN token, char **xref,
                                 int ngroups);


/*
**  Call tradspool_printfiles with the given Xref entries and return what it
**  printed in newly allocated memory.
*/
static char *
printfiles(const char *const *entries, int count)
{
    FILE *file;
    TOKEN token;
    char **xref;
    char *output;
    long size;
    int i;

    file = tmpfile();
    if (file == NULL)
        sysbail("cannot create a temporary file");
    token = TextToToken("@050000000001000000000000000700000000@");
    xref = bcalloc(count, sizeof(char *));
    for (i = 0; i < count; i++)
        xref[i] = bstrdup(entries[i]);
    tradspool_printfiles(file, token, xref, count);
    for (i = 0; i < count; i++)
        free(xref[i]);
    free(xref);

    size = ftell(file);
    if (size < 0)
        sysbail("cannot get the size of the temporary file");
    output = bcalloc(size + 1, 1);
    rewind(file);
    if (size > 0 && fread(output, size, 1, file) != 1)
        sysbail("cannot read the temporary file");
    fclose(file);
    return output;
}


int
main(int argc, char *argv[])
{
    static const char *const valid[][2] = {
        {"misc.test:42",         "misc/test/42\n"        },
        {"junk:1",               "junk/1\n"              },
        {"comp.lang.c++:007",    "comp/lang/c++/7\n"     },
        {"junk:000",             "junk/0\n"              },
        {"misc.test:4294967295", "misc/test/4294967295\n"},
    };
    static const char *const invalid[] = {
        "/etc:passwd",
        "a.b:../../x",
        ".hidden:1",
        "a..b:1",
        "a.b.:1",
        "a/b:1",
        ":1",
        "a.b:",
        "a.b:12x",
        "a.b:1:2",
        "a.b",
        "a.b:4294967296",
        "a.b:18446744073709551616",
    };
    static const char *const mixed[] = {"misc.test:42", "/etc:passwd",
                                        "a.b:12x", "example.config:3"};
    char *output;
    size_t i;

    /* Also provide the real path output to the storage/removal test. */
    if (argc > 1) {
        TOKEN token = {0};

        if (argc >= 4 && strcmp(argv[1], "--printfiles-token") == 0) {
            if (!IsToken(argv[2]))
                return 2;
            token = TextToToken(argv[2]);
            tradspool_printfiles(stdout, token, argv + 3, argc - 3);
            return fflush(stdout) == EOF ? 1 : 0;
        }
        if (argc < 3 || strcmp(argv[1], "--printfiles") != 0)
            return 2;
        tradspool_printfiles(stdout, token, argv + 2, argc - 2);
        return fflush(stdout) == EOF ? 1 : 0;
    }

    plan(ARRAY_SIZE(valid) + ARRAY_SIZE(invalid) + 1);

    /* Invalid primary entries use the token; invalid secondary entries
       are skipped.  Both are reported with a warning. */
    message_handlers_warn(0);

    for (i = 0; i < ARRAY_SIZE(valid); i++) {
        output = printfiles(&valid[i][0], 1);
        is_string(valid[i][1], output, "file for %s", valid[i][0]);
        free(output);
    }
    for (i = 0; i < ARRAY_SIZE(invalid); i++) {
        output = printfiles(&invalid[i], 1);
        is_string("@050000000001000000000000000700000000@\n", output,
                  "token cancellation for %s", invalid[i]);
        free(output);
    }
    output = printfiles(mixed, ARRAY_SIZE(mixed));
    is_string("misc/test/42\nexample/config/3\n", output,
              "only files for the valid entries of a crossposted article");
    free(output);

    return 0;
}
