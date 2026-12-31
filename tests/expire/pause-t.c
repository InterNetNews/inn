/* Check when expire resumes innd after it has paused the server. */

#define LIBTEST_NEW_FORMAT 1

#include "portable/system.h"

#include "portable/uio.h"

#include <fcntl.h>
#include <grp.h>
#include <pwd.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>

#include "inn/history.h"
#include "inn/inndcomm.h"
#include "inn/libinn.h"
#include "inn/vector.h"
#include "tap/basic.h"

int expire_main(int, char **);
static FILE *open_removal(const char *, const char *);
static int close_removal(FILE *);
#define main   expire_main
#define fopen  open_removal
#define fclose close_removal
#include "../../expire/expire.c"
#undef fclose
#undef fopen
#undef main

/* expire changes its directory, so all of its paths have to be absolute. */
static char *commands, *newdir, *removal_path;
static const char *history_method;
static bool server_paused;
static bool removal_test;
static enum {
    NO_FAILURE,
    WRITE_FAILURE,
    CLOSE_FAILURE
} removal_failure;

/* Keep the descriptor allocated while making writes fail portably. */
static void
make_readonly(FILE *file)
{
    int fd = open("/dev/null", O_RDONLY);

    if (fd < 0 || dup2(fd, fileno(file)) < 0)
        _exit(9);
    close(fd);
}

static FILE *
open_removal(const char *path, const char *mode)
{
    FILE *file = fopen(path, mode);

    if (file != NULL && removal_test && strcmp(path, removal_path) == 0) {
        if (setvbuf(file, NULL,
                    removal_failure == WRITE_FAILURE ? _IONBF : _IOFBF, BUFSIZ)
            != 0)
            _exit(9);
        if (removal_failure == WRITE_FAILURE)
            make_readonly(file);
    }
    return file;
}

static int
close_removal(FILE *file)
{
    if (removal_test && removal_failure == CLOSE_FAILURE
        && file == EXPunlinkfile)
        make_readonly(file);
    return fclose(file);
}

/* Record the commands sent to the server. */
static void
record(const char *command)
{
    FILE *f = fopen(commands, "a");

    if (f == NULL || fprintf(f, "%s ", command) < 0 || fclose(f) == EOF)
        _exit(9);
}

int
ICCopen(void)
{
    return 0;
}

int
ICCclose(void)
{
    return 0;
}

int
ICCreserve(const char *reason UNUSED)
{
    return 0;
}

int
ICCpause(const char *reason UNUSED)
{
    record("pause");
    server_paused = true;
    return 0;
}

int
ICCgo(const char *reason UNUSED)
{
    record("go");
    if (!server_paused)
        return 1;
    server_paused = false;
    return 0;
}

static void
write_file(const char *path, const char *text)
{
    FILE *f = fopen(path, "w");

    if (f == NULL || fputs(text, f) == EOF || fclose(f) == EOF)
        sysbail("cannot write %s", path);
}

static void
prepare_history(const char *config, const char *method)
{
    struct history *h;
    char *text = concat(config, "hismethod: ", method, "\n", (char *) 0);

    history_method = method;
    write_file("etc/inn.conf", text);
    free(text);
    h = HISopen("db/history", method, HIS_CREAT | HIS_RDWR);
    if (h == NULL || !HISremember(h, "<1@example.com>", time(NULL), time(NULL))
        || !HISclose(h))
        bail("cannot create %s history", method);
}

/* Run expire with the given options and output selection ("", -d or -f),
   and compare the commands. */
static void
test_expire(const char *output, const char *options, const char *expected,
            bool marker, bool marker_failure)
{
    const char *marker_path = "db/history.n.done";
    char *args = concat("expire ", options, (char *) 0);
    struct vector *argv = vector_split_space(args, NULL);
    struct stat st;
    char *label = concat(history_method, ": expire ", output, options,
                         removal_test ? " -z" : "",
                         removal_failure == WRITE_FAILURE   ? " (write error)"
                         : removal_failure == CLOSE_FAILURE ? " (close error)"
                                                            : "",
                         (char *) 0);
    char buffer[64] = "";
    FILE *f;
    int status;
    pid_t child;

    if (strcmp(output, "-d") == 0) {
        vector_add(argv, "-d");
        vector_add(argv, newdir);
        marker_path = "new/history.n.done";
    } else if (strcmp(output, "-f") == 0) {
        vector_add(argv, "-f");
        vector_add(argv, "alternate");
        marker_path = "db/alternate.n.done";
    }
    if (removal_test) {
        vector_add(argv, "-z");
        vector_add(argv, removal_path);
    }
    unlink(commands);
    unlink(marker_path);
    if (marker_failure && mkdir(marker_path, 0755) < 0)
        sysbail("cannot create marker failure fixture");
    vector_resize(argv, argv->count + 1);
    argv->strings[argv->count] = NULL;
    fflush(stdout);
    child = fork();
    if (child < 0)
        sysbail("cannot fork");
    if (child == 0) {
        alarm(10);
        /* Keep the output of expire out of the test results. */
        if (freopen("/dev/null", "w", stdout) == NULL)
            _exit(9);
        exit(expire_main((int) argv->count, argv->strings));
    }
    alarm(15);
    if (waitpid(child, &status, 0) != child)
        sysbail("cannot wait for expire");
    alarm(0);
    is_int(marker_failure || removal_failure != NO_FAILURE ? 1 << 8 : 0,
           status, "%s: exit status%s", label,
           marker_failure ? " after marker failure" : "");
    f = fopen(commands, "r");
    if (f != NULL) {
        if (fgets(buffer, sizeof(buffer), f) == NULL)
            buffer[0] = '\0';
        fclose(f);
    }
    is_string(expected, buffer, "%s: server commands", label);
    is_bool(marker, stat(marker_path, &st) == 0 && S_ISREG(st.st_mode),
            "%s: done file", label);
    if (marker_failure && rmdir(marker_path) < 0)
        sysbail("cannot remove marker failure fixture");
    vector_free(argv);
    free(args);
    free(label);
}

/* Store a real article and expire its old history entry.  The output
   failure must not hide the fact that HISexpire completed successfully. */
static void
test_removal(const char *config, const char *method, const char *output)
{
    char data[] = "Path: example.com!not-for-mail\r\n"
                  "Message-ID: <expired@example.com>\r\n"
                  "Newsgroups: example.test\r\n"
                  "Xref: example.com example.test:1\r\n\r\nBody\r\n.\r\n";
    struct iovec iov = {data, sizeof(data) - 1};
    ARTHANDLE article = ARTHANDLE_INITIALIZER;
    TOKEN token;
    struct history *h;
    time_t arrived = time(NULL) - 30 * 86400;
    bool rw = true;
    const char *result_path = "db/history";

    prepare_history(config, method);
    write_file("etc/expire.ctl", "/remember/:10\n0:1:10:never\n");
    if (!innconf_read(NULL) || !SMsetup(SM_RDWR, &rw) || !SMinit())
        bail("cannot initialize storage");
    unlink("spool/example/test/1");
    article.type = TOKEN_EMPTY;
    article.data = data;
    article.len = iov.iov_len;
    article.iov = &iov;
    article.iovcnt = 1;
    article.arrived = arrived;
    article.groups = (char *) "example.test:1";
    article.groupslen = strlen(article.groups);
    token = SMstore(article);
    if (token.type == TOKEN_EMPTY)
        bail("cannot store article: %s", SMerrorstr);
    SMshutdown();
    innconf_free(innconf);
    innconf = NULL;
    h = HISopen("db/history", method, HIS_RDWR);
    if (h == NULL
        || !HISwrite(h, "<expired@example.com>", arrived, arrived, 0, &token)
        || !HISclose(h))
        bail("cannot add expiring article to history");

    removal_test = true;
    test_expire(output, "", strcmp(method, "hisv6") == 0 ? "pause go " : "",
                false, false);
    removal_test = false;
    if (strcmp(output, "-d") == 0)
        result_path = "new/history.n";
    else if (strcmp(output, "-f") == 0)
        result_path = "db/alternate.n";
    h = HISopen(result_path, method, HIS_RDONLY);
    ok(h != NULL && !HIScheck(h, "<expired@example.com>")
           && HIScheck(h, "<1@example.com>"),
       "%s: expire %s -z: history pass completed", method, output);
    if (h != NULL)
        HISclose(h);
}

int
main(void)
{
    static const char *const dirs[] = {"etc", "db", "new", "spool"};
    char *tmpdir, *start, *cwd, *config, *inn_conf;
    struct passwd *pwd = getpwuid(geteuid());
    struct group *grp = getgrgid(getegid());
    size_t i;

    if (pwd == NULL || grp == NULL)
        skip_all("current user or group has no name");
    plan((11 + 4) * 3 + (7 + 3) * 4);

    start = getcwd(NULL, 0);
    tmpdir = test_tmpdir();
    if (chdir(tmpdir) < 0)
        sysbail("cannot enter %s", tmpdir);
    for (i = 0; i < ARRAY_SIZE(dirs); i++)
        if (mkdir(dirs[i], 0755) < 0)
            sysbail("cannot create %s", dirs[i]);
    cwd = getcwd(NULL, 0);
    if (start == NULL || cwd == NULL)
        sysbail("cannot get working directory");
    xasprintf(&config,
              "domain: example.com\nmta: \"/bin/false\"\n"
              "enableoverview: false\ngroupbaseexpiry: false\n"
              "runasuser: \"%s\"\nrunasgroup: \"%s\"\npathnews: \"%s\"\n"
              "pathspool: \"%s/spool\"\npathdb: \"%s/db\"\n"
              "pathhistory: \"%s/db\"\npatharticles: \"%s/spool\"\n",
              pwd->pw_name, grp->gr_name, cwd, cwd, cwd, cwd, cwd);
    write_file("etc/storage.conf",
               "method tradspool { newsgroups: * class: 0 }\n");
    write_file("etc/expire.ctl", "/remember/:10\n*:A:1:10:never\n");
    write_file("db/active", "example.test 1 0 y\n");
    commands = concatpath(cwd, "commands");
    newdir = concatpath(cwd, "new");
    removal_path = concatpath(cwd, "remove.list");
    inn_conf = concatpath(cwd, "etc/inn.conf");
    if (setenv("INNCONF", inn_conf, 1) < 0)
        sysbail("cannot set INNCONF");
    prepare_history(config, "hisv6");

    /* The caller installs a history made with -d or -f and resumes innd. */
    test_expire("-d", "", "pause ", true, false);
    test_expire("-d", " -t", "pause go ", false, false);
    test_expire("-d", " -x", "pause go ", false, false);
    test_expire("", "", "pause go ", false, false);
    test_expire("", " -t", "pause go ", false, false);
    test_expire("", " -x", "pause go ", false, false);
    test_expire("-d", "", "pause go ", false, true);
    test_expire("-f", "", "pause ", true, false);
    test_expire("-f", " -t", "pause go ", false, false);
    test_expire("-f", " -x", "pause go ", false, false);
    test_expire("-f", "", "pause go ", false, true);

    test_removal(config, "hisv6", "");
    for (removal_failure = WRITE_FAILURE; removal_failure <= CLOSE_FAILURE;
         removal_failure++) {
        test_removal(config, "hisv6", "");
        test_removal(config, "hisv6", "-d");
        test_removal(config, "hisv6", "-f");
    }
    removal_failure = NO_FAILURE;

#ifdef HAVE_SQLITE3
    /* In-place expiry never pauses the server.  A go would fail because
       innd is already running, making a successful expire report failure.
       Tracing ignores alternate-output options for this history method. */
    prepare_history(config, "hissqlite");
    test_expire("", "", "", false, false);
    test_expire("", " -t", "", false, false);
    test_expire("-d", " -t", "", false, false);
    test_expire("-f", " -t", "", false, false);
    for (removal_failure = NO_FAILURE; removal_failure <= CLOSE_FAILURE;
         removal_failure++)
        test_removal(config, "hissqlite", "");
    removal_failure = NO_FAILURE;
#else
    skip_block(4 * 3 + 3 * 4, "SQLite support not compiled");
#endif

    if (system("rm -rf etc db new spool commands remove.list") != 0)
        sysdiag("cannot remove test files");
    if (chdir(start) < 0)
        sysbail("cannot return to %s", start);
    test_tmpdir_free(tmpdir);
    free(commands);
    free(newdir);
    free(removal_path);
    free(inn_conf);
    free(config);
    free(cwd);
    free(start);
    return 0;
}
