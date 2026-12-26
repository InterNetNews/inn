/* Test tombstone accounting through the real delayed-removal callbacks. */

#define LIBTEST_NEW_FORMAT 1

#include "portable/system.h"

#include "inn/innconf.h"
#include "inn/libinn.h"
#include "inn/messages.h"
#include "inn/storage.h"
#include "tap/basic.h"

#include "../../storage/ovinterface.h"

/* Read the bytes appended since offset, leaving the stream at its end. */
static char *
appended(FILE *file, long offset)
{
    long end;
    size_t length;
    char *text;

    if (fflush(file) == EOF || (end = ftell(file)) < offset)
        sysbail("cannot measure delayed-removal output");
    length = end - offset;
    text = bcalloc(length + 1, 1);
    if (fseek(file, offset, SEEK_SET) != 0
        || fread(text, 1, length, file) != length
        || fseek(file, 0, SEEK_END) != 0)
        sysbail("cannot read delayed-removal output");
    return text;
}

static void
check_case(TOKEN token, const char *const *entries, int count,
           const char *paths, bool complete, const char *description)
{
    char **xref;
    char *output, *expected;
    long path_offset, token_offset;
    int i;

    path_offset = ftell(EXPunlinkfile);
    token_offset = ftell(OVtombstonefile);
    if (path_offset < 0 || token_offset < 0)
        sysbail("cannot get output position");
    /* Keep xref non-NULL for an empty list to exercise delayed removal. */
    xref = bcalloc(count + 1, sizeof(char *));
    for (i = 0; i < count; i++)
        xref[i] = bstrdup(entries[i]);
    OVEXPremove(token, false, xref, count);
    output = appended(EXPunlinkfile, path_offset);
    is_string(paths, output, "%s: removal paths", description);
    free(output);
    output = appended(OVtombstonefile, token_offset);
    expected =
        complete ? concat(TokenToText(token), "\n", (char *) 0) : bstrdup("");
    is_string(expected, output, "%s: tombstone", description);
    free(expected);
    free(output);
    for (i = 0; i < count; i++)
        free(xref[i]);
    free(xref);
}

int
main(void)
{
    static const char *const valid[] = {"example.test:007"};
    static const char *const invalid[] = {"example.test:"};
    static const char *const partial[] = {"example.test:7", "example.config:"};
    char *path, *tmpdir;
    TOKEN token;

    plan(16);
    message_handlers_notice(0);
    message_handlers_warn(0);
    path = test_file_path("data/etc/inn.conf");
    if (!innconf_read(path))
        bail("cannot read test configuration");
    test_file_path_free(path);
    path = test_file_path("data/etc");
    free(innconf->pathetc);
    innconf->pathetc = bstrdup(path);
    test_file_path_free(path);
    tmpdir = test_tmpdir();
    if (setenv("TMPDIR", tmpdir, true) != 0)
        sysbail("cannot set temporary directory");
    free(innconf->pathspool);
    innconf->pathspool = bstrdup(tmpdir);
    if (!SMinit())
        bail("cannot initialize storage");
    EXPunlinkfile = tmpfile();
    OVtombstonefile = tmpfile();
    if (EXPunlinkfile == NULL || OVtombstonefile == NULL)
        sysbail("cannot create output streams");

    token = TextToToken("@050000000001000000000000000700000000@");
    check_case(token, valid, 1, "example/test/7\n", true, "complete list");
    check_case(token, invalid, 1, "@050000000001000000000000000700000000@\n",
               true, "malformed primary uses token cancellation");
    check_case(token, partial, 2, "example/test/7\n", false,
               "partial crosspost list");
    check_case(token, NULL, 0, "", false, "empty list");
    check_case(token, valid, 1, "example/test/7\n", true,
               "complete list after skipped entries");

    /* Timehash is unconfigured, so this attempts late initialization. */
    check_case(TextToToken("@020000000001000000000000000700000000@"), valid, 1,
               "", false, "unconfigured storage method");

    /* A backend that cannot initialize must not confirm removal either. */
    SMshutdown();
    innconf->storeonxref = false;
    if (SMinit())
        bail("invalid storage configuration unexpectedly initialized");
    check_case(token, valid, 1, "", false, "storage initialization failure");
    check_case(token, valid, 1, "", false, "previous initialization failure");

    fclose(EXPunlinkfile);
    fclose(OVtombstonefile);
    EXPunlinkfile = OVtombstonefile = NULL;
    SMshutdown();
    innconf_free(innconf);
    innconf = NULL;
    test_tmpdir_free(tmpdir);
    return 0;
}
