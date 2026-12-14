/* Tests for the embedded innd Perl and Python hooks. */

/* Avoid glibc's inline definition of syslog in this test. */
#undef _FORTIFY_SOURCE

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
/* Capture errors from Python hooks and module imports.  After PYclose
   finalizes Python we can no longer inspect the interpreter's state. */
static char last_error[512];

__attribute__((__format__(printf, 2, 0))) static void
capture_error(int priority, const char *format, va_list args)
{
    if (priority == L_ERROR)
        vsnprintf(last_error, sizeof(last_error), format, args);
}

__attribute__((__format__(printf, 2, 3))) void
syslog(int priority, const char *format, ...)
{
    va_list args;

    va_start(args, format);
    capture_error(priority, format, args);
    va_end(args);
}

/* With _FORTIFY_SOURCE, glibc redirects syslog to __syslog_chk with
   GCC and may use __vsyslog_chk with Clang. */
#    ifdef __GLIBC__
void __syslog_chk(int, int, const char *, ...)
    __attribute__((__format__(printf, 3, 4)));
void __vsyslog_chk(int, int, const char *, va_list)
    __attribute__((__format__(printf, 3, 0)));

void
__syslog_chk(int priority, int flag UNUSED, const char *format, ...)
{
    va_list args;

    va_start(args, format);
    capture_error(priority, format, args);
    va_end(args);
}

void
__vsyslog_chk(int priority, int flag UNUSED, const char *format, va_list args)
{
    capture_error(priority, format, args);
}
#    endif

static void
write_filter(const char *path, const char *filter)
{
    FILE *script;

    script = fopen(path, "w");
    if (script == NULL)
        sysbail("cannot create Python filter");
    if (fputs(filter, script) == EOF || fclose(script) == EOF)
        sysbail("cannot write Python filter");
}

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
        "class BadRepr(Exception):\n"
        "    def __repr__(self):\n"
        "        raise ValueError('bad exception representation')\n"
        "class Filter:\n"
        "    def filter_art(self, art):\n"
        "        if art['__LINES__'] == 0:\n"
        "            raise RuntimeError('filter_art test exception')\n"
        "        if art['__LINES__'] == 1:\n"
        "            return BadTruth()\n"
        "        if art['__LINES__'] == 2:\n"
        "            return True\n"
        "        return 'article rejection'\n"
        "    def filter_messageid(self, msgid):\n"
        "        if 'raise' in msgid:\n"
        "            raise RuntimeError('filter_messageid test exception')\n"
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
        "    def filter_mode(self, oldmode, newmode, reason):\n"
        "        if newmode == 'running':\n"
        "            b'\\xff'.decode('utf-8')\n"
        "        raise BadRepr()\n"
        "    def filter_before_reload(self):\n"
        "        raise RuntimeError()\n"
        "INN.set_filter_hook(Filter())\n";
    static const char replacement[] =
        "import INN\n"
        "class Filter:\n"
        "    def filter_messageid(self, msgid):\n"
        "        return 'reloaded filter'\n"
        "    def filter_close(self):\n"
        "        raise ValueError('close callback')\n"
        "INN.set_filter_hook(Filter())\n";
    static const char invalid[] = "Python filter returned an invalid result";
    ARTDATA data = {0};
    char article_id[] = "<article@example>trailing";
    char directory[] = "hooks-python.XXXXXX";
    char yes[] = "y";
    char *enable[] = {yes, NULL};
    char expected[32];
    char *config;
    char *path;
    char *result;
    const char length_id[] = "<length-check@example>";
    char mode_reason[] = "test mode change";
#    if PY_MAJOR_VERSION >= 3
    /* A six-byte sequence accepted by is_valid_utf8 but not by Python. */
    char invalid_reason[] = "\374\277\277\277\277\277";
#    endif

    if (mkdtemp(directory) == NULL)
        sysbail("cannot create Python filter directory");
    path = concatpath(directory, "filter_innd.py");
    write_filter(path, filter);

    config = test_file_path("data/etc/inn.conf");
    if (config == NULL || !innconf_read(config))
        bail("cannot read test inn.conf");
    test_file_path_free(config);
    free(innconf->pathfilter);
    innconf->pathfilter = xstrdup(directory);
    setenv("PYTHONDONTWRITEBYTECODE", "1", 1);
    PYsetup();

    ok(PythonFilterActive, "enable the Python filter");
    data.HdrContent[HDR__MESSAGE_ID].Value = article_id;
    data.HdrContent[HDR__MESSAGE_ID].Length = strlen("<article@example>");
    result = PYartfilter(&data, NULL, 0, 0);
    ok(result == NULL, "pass the article on after a filter_art exception");
    ok(strstr(last_error, " on <article@example>: ") != NULL,
       "log only the article Message-ID with the filter_art exception");
    ok(PyErr_Occurred() == NULL, "clear the filter_art exception");
    ok(!PythonFilterActive, "disable filtering after a filter_art exception");
    PYfilter(true);
    result = PYartfilter(&data, NULL, 0, 2);
    is_string(invalid, result, "reject an invalid filter_art result");
    is_string(invalid, PYartfilter(&data, NULL, 0, 1),
              "reject an article when testing the result raises an exception");
    ok(PyErr_Occurred() == NULL, "clear the article truth test exception");
    ok(PythonFilterActive,
       "keep filtering after the article truth test fails");
    is_string("article rejection", PYartfilter(&data, NULL, 0, 3),
              "filter the next article");

    ok(run_midfilter("<raise@example>trailing", 15) == NULL,
       "pass the offer on after a filter_messageid exception");
    ok(strstr(last_error, " on <raise@example>: ") != NULL,
       "log only the offered Message-ID with the filter_messageid exception");
    ok(PyErr_Occurred() == NULL, "clear the filter_messageid exception");
    ok(!PythonFilterActive,
       "disable filtering after a filter_messageid exception");
    PYfilter(true);
    is_string(invalid, run_midfilter("<badtruth@example>", 18),
              "reject an offer when testing the result raises an exception");
    ok(PyErr_Occurred() == NULL, "clear the message-ID truth test exception");
    ok(PythonFilterActive,
       "keep filtering after the message-ID truth test fails");
    is_string("valid rejection", run_midfilter("<valid@example>", 15),
              "filter the next offer");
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

#    if PY_MAJOR_VERSION >= 3
    PYmode(OMrunning, OMpaused, invalid_reason);
    ok(strstr(last_error, "filter_mode arguments") != NULL
           && strstr(last_error, "UnicodeDecodeError") != NULL,
       "log the error converting the mode reason");
    ok(PyErr_Occurred() == NULL, "clear the mode conversion error");
    ok(PythonFilterActive, "keep filtering after a mode conversion error");
    is_string("valid rejection", run_midfilter("<valid@example>", 15),
              "filter the next offer after a mode conversion error");
#    else
    skip_block(4, "Python 2 passes the mode reason as bytes");
#    endif

    PYmode(OMrunning, OMpaused, mode_reason);
    ok(PyErr_Occurred() == NULL,
       "clear the error formatting a mode exception");
    ok(!PythonFilterActive, "disable filtering after a filter_mode exception");
    PYfilter(true);
    PYmode(OMpaused, OMrunning, mode_reason);
    ok(strstr(last_error, "filter_mode method raised") != NULL
           && strstr(last_error, "UnicodeDecodeError") != NULL,
       "log a decoding error raised inside filter_mode");
    ok(PyErr_Occurred() == NULL, "clear the filter_mode decoding error");
    ok(!PythonFilterActive,
       "disable filtering when filter_mode fails to decode");

    write_filter(path, replacement);
    ok(PYreadfilter(), "reload despite a filter_before_reload exception");
    ok(PyErr_Occurred() == NULL, "clear the filter_before_reload exception");
    ok(strstr(last_error, "filter_before_reload") != NULL
           && strstr(last_error, "RuntimeError") != NULL,
       "log the exception type even without a message");
    ok(PythonFilterActive, "a successful reload enables filtering");
    is_string("reloaded filter", run_midfilter("<valid@example>", 15),
              "use the replacement filter");

    write_filter(path, "def broken(:\n");
    ok(!PYreadfilter(), "reject a syntactically invalid replacement");
    ok(!PythonFilterActive, "disable filtering after a failed reload");
    ok(strstr(last_error, "reload") != NULL
           && strstr(last_error, "SyntaxError") != NULL,
       "log the syntax error during reload");
    ok(PyErr_Occurred() == NULL, "clear the syntax error");
    ok(PYcontrol(enable) == NULL,
       "re-enable the filter with ctlinnd python y");
    is_string("reloaded filter", run_midfilter("<valid@example>", 15),
              "the previous filter still rejects the offer");
    ok(PythonFilterActive, "keep filtering after the next offer");
    ok(PyErr_Occurred() == NULL, "leave no exception pending after the offer");

    PYclose();
    ok(strstr(last_error, "filter_close") != NULL
           && strstr(last_error, "close callback") != NULL,
       "log the filter_close exception");
    ok(!Py_IsInitialized(),
       "finalize Python despite a filter_close exception");

    /* A failed import must not leave a partially registered filter that
       ctlinnd python y can enable, even after another attempt to load it. */
    write_filter(path, "import INN\n"
                       "INN.set_filter_hook(object())\n"
                       "raise RuntimeError('incomplete filter')\n");
    PYsetup();
    ok(!PythonFilterActive, "leave filtering disabled after a failed import");
    ok(strstr(last_error, "incomplete filter") != NULL,
       "log the startup exception");
    ok(PyErr_Occurred() == NULL, "clear the startup exception");
    ok(PYcontrol(enable) != NULL, "discard the incomplete filter at startup");
    last_error[0] = '\0';
    ok(!PYreadfilter(), "fail to reload the incomplete filter");
    ok(strstr(last_error, "incomplete filter") != NULL,
       "log the exception on retry");
    ok(PyErr_Occurred() == NULL, "clear the exception on retry");
    ok(PYcontrol(enable) != NULL, "discard the incomplete filter on retry");
    write_filter(path, replacement);
    ok(PYreadfilter() && PythonFilterActive, "load a repaired module");
    is_string("reloaded filter", run_midfilter("<valid@example>", 15),
              "the repaired filter rejects normally");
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
    count += 60;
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
