/* Tests for the embedded innd Perl and Python hooks. */

#include "portable/system.h"

#if DO_PYTHON
#    define PY_SSIZE_T_CLEAN
#    include "Python.h"
#endif

#include "../../innd/innd.h"
#include "inn/innconf.h"
#include "inn/libinn.h"
#include "innperl.h"
#define LIBTEST_NEW_FORMAT 1
#include "tap/basic.h"

#if DO_PERL
static char *addhist_arguments[5];
static int addhist_calls;
const char *test_CCaddhist(char *arguments[]);

/* Capture the arguments supplied by the Perl callback instead of changing
   the history database. */
const char *
test_CCaddhist(char *arguments[])
{
    int i;

    for (i = 0; i < 5; i++) {
        free(addhist_arguments[i]);
        addhist_arguments[i] = xstrdup(arguments[i]);
    }
    addhist_calls++;
    return NULL;
}

static void
test_perl(void)
{
    char file[] = "./hooks-perl.XXXXXX";
    FILE *script;
    int fd;
    int i;

    fd = mkstemp(file);
    if (fd < 0)
        sysbail("cannot create Perl filter");
    script = fdopen(fd, "w");
    if (script == NULL)
        sysbail("cannot open Perl filter");
    fprintf(script, "sub filter_art { return ''; }\n1;\n");
    if (fclose(script) == EOF)
        sysbail("cannot write Perl filter");

    PERLsetup(NULL, file, "filter_art");
    PLxsinit();
    script = fopen(file, "w");
    if (script == NULL)
        sysbail("cannot reopen Perl filter");
    fprintf(script, "sub filter_art { return ''; }\n"
                    "die 'addhist failed' unless "
                    "INN::addhist('<perl-addhist@example>', 100, 200, 300, "
                    "'@050000000000000000000000000000000000@');\n"
                    "1;\n");
    if (fclose(script) == EOF)
        sysbail("cannot rewrite Perl filter");
    ok(PERLreadfilter(file, "filter_art"), "load the Perl filter");
    is_int(1, addhist_calls, "call INN::addhist once");
    is_string("<perl-addhist@example>", addhist_arguments[0],
              "pass the message-ID");
    is_string("100", addhist_arguments[1], "pass the arrival time");
    is_string("300", addhist_arguments[2], "pass expiry before posting time");
    is_string("200", addhist_arguments[3], "pass the article posting time");
    is_string("@050000000000000000000000000000000000@", addhist_arguments[4],
              "pass the storage token");

    PerlClose();
    unlink(file);
    for (i = 0; i < 5; i++)
        free(addhist_arguments[i]);
}
#endif /* DO_PERL */

#if DO_PYTHON
static char *
run_midfilter(const char *message_id, int length)
{
    char *copy;
    char *result;

    copy = xstrdup(message_id);
    result = PYmidfilter(copy, length);
    free(copy);
    return result;
}

static void
test_python(void)
{
    static const char filter[] =
        "import INN\n"
        "class BadTruth:\n"
        "    def __bool__(self):\n"
        "        raise ValueError('bad truth value')\n"
        "    def __nonzero__(self):\n"
        "        raise ValueError('bad truth value')\n"
        "class Filter:\n"
        "    def filter_art(self, art):\n"
        "        return True\n"
        "    def filter_messageid(self, msgid):\n"
        "        if 'truthy' in msgid:\n"
        "            return True\n"
#    if PY_MAJOR_VERSION >= 3
        "        if 'bytes' in msgid:\n"
        "            return b'spam'\n"
#    endif
        "        if 'surrogate' in msgid:\n"
        "            return u'\\udcff'\n"
        "        if 'badtruth' in msgid:\n"
        "            return BadTruth()\n"
        "        if 'false' in msgid:\n"
        "            return False\n"
        "        if 'zero' in msgid:\n"
        "            return 0\n"
        "        if 'length' in msgid:\n"
        "            return str(len(msgid))\n"
        "        if 'hashtrim' in msgid:\n"
        "            a = INN.hashstring('abc  \\n', 1)\n"
        "            b = INN.hashstring('abc', 1)\n"
        "            return 'hash-equal' if a == b else 'hash-differ'\n"
        "        if 'hashbound' in msgid:\n"
        "            INN.hashstring('a b', 10)\n"
        "            return 'hash-bound-returned'\n"
        "        return 'valid rejection'\n"
        "INN.set_filter_hook(Filter())\n";
    static const char invalid[] = "Python filter returned an invalid result";
    ARTDATA data = {0};
    char directory[] = "hooks-python.XXXXXX";
    char expected[32];
    char *config;
    char *path;
    char *result;
    FILE *script;
    const char length_id[] = "<length-check@example>";

    if (mkdtemp(directory) == NULL)
        sysbail("cannot create Python filter directory");
    path = concatpath(directory, "filter_innd.py");
    script = fopen(path, "w");
    if (script == NULL)
        sysbail("cannot create Python filter");
    if (fputs(filter, script) == EOF || fclose(script) == EOF)
        sysbail("cannot write Python filter");

    config = test_file_path("data/etc/inn.conf");
    if (config == NULL || !innconf_read(config))
        bail("cannot read test inn.conf");
    test_file_path_free(config);
    free(innconf->pathfilter);
    innconf->pathfilter = xstrdup(directory);
    setenv("PYTHONDONTWRITEBYTECODE", "1", 1);
    PYsetup();

    ok(PythonFilterActive, "enable the Python filter");
    result = PYartfilter(&data, NULL, 0, 0);
    is_string(invalid, result, "reject an invalid filter_art result");
    is_string("valid rejection", run_midfilter("<valid@example>", 15),
              "keep a valid rejection reason");
    is_string(invalid, run_midfilter("<truthy@example>", 16),
              "reject a truthy non-string");
#    if PY_MAJOR_VERSION >= 3
    is_string(invalid, run_midfilter("<bytes@example>", 15),
              "reject Python 3 bytes");
#    else
    skip("Python 3 bytes are not distinct under Python 2");
#    endif
    is_string(invalid, run_midfilter("<surrogate@example>", 19),
              "reject a string that cannot be encoded");
    is_string(invalid, run_midfilter("<badtruth@example>", 18),
              "reject a result whose truth test fails");
    ok(run_midfilter("<false@example>", 15) == NULL,
       "accept a legacy False result");
    ok(run_midfilter("<zero@example>", 14) == NULL,
       "accept a legacy zero result");
    snprintf(expected, sizeof(expected), "%zu", strlen(length_id));
    is_string(expected, PYmidfilter((char *) length_id, strlen(length_id)),
              "pass the full Message-ID length");
    is_string("hash-equal", run_midfilter("<hashtrim@example>", 18),
              "trim trailing whitespace before hashing");
    is_string("hash-bound-returned", run_midfilter("<hashbound@example>", 19),
              "bound line removal by the supplied string");

    PYclose();
    innconf_free(innconf);
    innconf = NULL;
    unlink(path);
    rmdir(directory);
    free(path);
}
#endif /* DO_PYTHON */

int
main(void)
{
    int count = 0;

#if DO_PERL
    count += 7;
#endif
#if DO_PYTHON
    count += 12;
#endif
    if (count == 0)
        skip_all("INN built without Perl or Python");
    plan(count);
    alarm(30);
    message_handlers_notice(0);
#if DO_PERL
    test_perl();
#endif
#if DO_PYTHON
    test_python();
#endif
    return 0;
}
