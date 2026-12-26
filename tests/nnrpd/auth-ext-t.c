/*  Test suite for auth_external.
**
**  Written by Russ Allbery in 2005.
**
**  Various bug fixes, code and documentation improvements since then
**  in 2005, 2014, 2018, 2020, 2021, 2026.
*/

#define LIBTEST_NEW_FORMAT 1

#include "portable/system.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#ifdef HAVE_SYS_SELECT_H
#    include <sys/select.h>
#endif

#include "inn/libinn.h"
#include "inn/messages.h"
#include "tap/basic.h"
#include "tap/messages.h"
#include "tap/string.h"

#include "../../nnrpd/nnrpd.h"

/* Need this because nnrpd is still bad about global variables. */
double IDLEtime = 0;

/* Descriptor opened by log_open_fd and the number of calls to it. */
static int logged_fd = -1;
static int log_calls = 0;

/* A pipe whose write end the helper inherits, and whether log_wait_exit saw
   the helper exit. */
static int exit_pipe[2] = {-1, -1};
static bool exit_seen = false;

/* Whether the caller received SIGPIPE. */
static volatile sig_atomic_t got_pipe = 0;

/* The basic information that we always send to the program. */
static const char info[] = "\
ClientHost: example.com\r\n\
ClientIP: 10.10.10.10\r\n\
ClientPort: 50000\r\n\
LocalIP: 10.0.0.2\r\n\
LocalPort: 119\r\n";

/* The additional information sent to authenticators. */
static const char userinfo[] = "\
ClientAuthname: tester\r\n\
ClientPassword: s0pers3cret\r\n";

/* Allocate a new client struct and fill it out with our test data. */
static struct client *
client_new(void)
{
    struct client *client;

    client = xmalloc(sizeof(struct client));
    strlcpy(client->host, "example.com", sizeof(client->host));
    strlcpy(client->ip, "10.10.10.10", sizeof(client->ip));
    strlcpy(client->serverip, "10.0.0.2", sizeof(client->serverip));
    client->port = 50000;
    client->serverport = 119;
    return client;
}

/* Validate the input file against the expected data.  Takes a flag indicating
   whether we ran an authenticator. */
static void
validate_input(bool auth)
{
    char *wanted, *seen;

    if (auth)
        wanted = concat(info, userinfo, ".\r\n", (char *) 0);
    else
        wanted = concat(info, ".\r\n", (char *) 0);
    seen = ReadInFile("input", NULL);
    if (seen == NULL) {
        syswarn("unable to read input");
        ok(false, "no input");
    } else {
        is_string(wanted, seen, "input is as expected");
        free(seen);
    }
    unlink("input");
    free(wanted);
}

/* Run the test authenticator, checking its input and output.  Takes the fake
   client struct, the argument to pass to the authenticator, the expected
   username, and the expected error output.  Tries it both as a resolver and
   an authenticator to be sure there are no surprises.  Returns the next test
   number. */
static void
test_external(struct client *client, const char *arg, const char *user,
              const char *error)
{
    char *auth_test_path, *result, *command;

    diag("mode %s", arg);

    auth_test_path = test_file_path("nnrpd/auth-test");
    if (auth_test_path == NULL)
        bail("cannot find nnrpd/auth-test helper");

    basprintf(&command, "%s %s", auth_test_path, arg);
    errors_capture();
    result = auth_external(client, command, ".", NULL, NULL);
    errors_uncapture();
    validate_input(false);
    is_string(user, result, "user");
    free(result);
    is_string(error, errors, "errors");
    if (errors && (error == NULL || strcmp(error, errors) != 0))
        warn("%s", errors);
    free(errors);
    errors = NULL;

    errors_capture();
    result = auth_external(client, command, ".", "tester", "s0pers3cret");
    errors_uncapture();
    validate_input(true);
    is_string(user, result, "user with username and password");
    free(result);
    is_string(error, errors, "errors with username and password");
    if (errors && (error == NULL || strcmp(error, errors) != 0))
        warn("%s", errors);
    free(errors);
    errors = NULL;

    free(command);
    test_file_path_free(auth_test_path);
}

/* A warn and notice handler that opens a descriptor and keeps it, as
   syslog() does when it (re)connects to the log socket.  It runs while
   auth_external is still working, after the helper has exited. */
static void
log_open_fd(size_t len UNUSED, const char *fmt UNUSED, va_list args UNUSED,
            int error UNUSED)
{
    log_calls++;
    if (logged_fd < 0)
        logged_fd = open("/dev/null", O_RDONLY);
}

/* Run the test authenticator with a handler that opens a descriptor while
   auth_external logs the exit status, and check that auth_external does not
   close that descriptor afterwards.  The pipes to the helper are already
   closed at that point, so the new descriptor may reuse one of their
   numbers. */
static void
test_fd_reuse(struct client *client, const char *arg)
{
    char *auth_test_path, *result, *command;

    diag("descriptor reuse, mode %s", arg);

    auth_test_path = test_file_path("nnrpd/auth-test");
    if (auth_test_path == NULL)
        bail("cannot find nnrpd/auth-test helper");
    basprintf(&command, "%s %s", auth_test_path, arg);

    logged_fd = -1;
    log_calls = 0;
    message_handlers_warn(1, log_open_fd);
    message_handlers_notice(1, log_open_fd);
    result = auth_external(client, command, ".", NULL, NULL);
    errors_uncapture();
    unlink("input");
    is_string(NULL, result, "no user from %s", arg);
    free(result);
    ok(log_calls > 0 && logged_fd >= 0, "%s: log handler opened a descriptor",
       arg);
    ok(logged_fd >= 0 && fcntl(logged_fd, F_GETFD) >= 0,
       "%s: descriptor opened while logging still open afterwards", arg);
    if (logged_fd >= 0)
        close(logged_fd);
    logged_fd = -1;

    free(command);
    test_file_path_free(auth_test_path);
}

/* A warn and notice handler that stores the message in errors as
   errors_capture does.  The first call also waits for the helper to exit.
   The helper inherited the write end of exit_pipe, so once this process has
   closed its own copy, the read end reports end of file when the helper is
   gone. */
static void __attribute__((__format__(printf, 2, 0)))
log_wait_exit(size_t len UNUSED, const char *fmt, va_list args,
              int error UNUSED)
{
    char *message, *new_errors;
    char byte;
    fd_set set;
    struct timeval tv;

    bvasprintf(&message, fmt, args);
    basprintf(&new_errors, "%s%s\n", errors == NULL ? "" : errors, message);
    free(message);
    free(errors);
    errors = new_errors;

    if (exit_pipe[1] < 0)
        return;
    close(exit_pipe[1]);
    exit_pipe[1] = -1;
    FD_ZERO(&set);
    FD_SET(exit_pipe[0], &set);
    tv.tv_sec = 10;
    tv.tv_usec = 0;
    if (select(exit_pipe[0] + 1, &set, NULL, NULL, &tv) == 1)
        exit_seen = (read(exit_pipe[0], &byte, 1) == 0);
}

/* Run the test authenticator in a mode that writes a valid User line, an
   error, and a line that is too long, and then exits successfully.  The log
   handler holds auth_external at the error until the helper has exited, so
   the long line and the end of standard error are waiting together and the
   exit status is already known when auth_external goes on.  The user must be
   refused and the long line reported all the same. */
static void
test_too_long(struct client *client)
{
    char *auth_test_path, *result, *command;

    diag("mode too-long");

    auth_test_path = test_file_path("nnrpd/auth-test");
    if (auth_test_path == NULL)
        bail("cannot find nnrpd/auth-test helper");
    basprintf(&command, "%s too-long", auth_test_path);

    if (pipe(exit_pipe) < 0)
        sysbail("cannot create pipe");
    exit_seen = false;
    free(errors);
    errors = NULL;
    message_handlers_warn(1, log_wait_exit);
    message_handlers_notice(1, log_wait_exit);
    result = auth_external(client, command, ".", NULL, NULL);
    errors_uncapture();
    if (exit_pipe[1] >= 0)
        close(exit_pipe[1]);
    close(exit_pipe[0]);
    exit_pipe[0] = -1;
    exit_pipe[1] = -1;
    validate_input(false);
    ok(exit_seen, "helper exited while its error was logged");
    is_string(NULL, result, "no user after a line that is too long");
    free(result);
    is_string("example.com auth: program error: This is an error\n"
              "example.com auth: output too long from program\n",
              errors, "line that is too long is reported");
    free(errors);
    errors = NULL;

    free(command);
    test_file_path_free(auth_test_path);
}

/* Run the test authenticator in the mode where it sends a username, then
   writes nothing until it is killed, and exits with status 0 on SIGTERM.
   nnrpd kills it after its timeout, and the username must be discarded.
   A helper that is never killed exits with status 1, which nnrpd logs, so
   the timeout must be the only message.  This takes five seconds, so it is
   only run once, without a password. */
static void
test_timeout(struct client *client)
{
    char *auth_test_path, *result, *command;

    diag("mode timeout");

    auth_test_path = test_file_path("nnrpd/auth-test");
    if (auth_test_path == NULL)
        bail("cannot find nnrpd/auth-test helper");

    basprintf(&command, "%s timeout", auth_test_path);
    errors_capture();
    result = auth_external(client, command, ".", NULL, NULL);
    errors_uncapture();
    validate_input(false);
    is_string(NULL, result, "no user after a timeout");
    free(result);
    is_string("example.com auth: program timeout\n", errors,
              "only the timeout is reported");
    free(errors);
    errors = NULL;

    free(command);
    test_file_path_free(auth_test_path);
}

/* Stands for the handler with which nnrpd notices a lost client. */
static void
catch_pipe(int sig UNUSED)
{
    got_pipe = 1;
}

/* Run the test authenticator in the mode where it exits without reading its
   input.  The password does not fit into a pipe, so auth_external is always
   still writing when the helper exits.  The caller's SIGPIPE handler must not
   run, and must be in place again afterwards. */
static void
test_early_exit(struct client *client)
{
    char *auth_test_path, *result, *command, *password;
    size_t size = 4 * 1024 * 1024;

    diag("mode early-exit");

    auth_test_path = test_file_path("nnrpd/auth-test");
    if (auth_test_path == NULL)
        bail("cannot find nnrpd/auth-test helper");
    basprintf(&command, "%s early-exit", auth_test_path);
    password = xmalloc(size + 1);
    memset(password, 'x', size);
    password[size] = '\0';

    xsignal(SIGPIPE, catch_pipe);
    errors_capture();
    alarm(10);
    result = auth_external(client, command, ".", "tester", password);
    alarm(0);
    errors_uncapture();
    is_string(NULL, result, "no user from a helper that ignores its input");
    free(result);
    is_string("example.com auth: program exited with status 1\n", errors,
              "exit status of that helper is reported");
    free(errors);
    errors = NULL;
    ok(!got_pipe, "SIGPIPE from the helper is not a lost client");
    ok(xsignal(SIGPIPE, SIG_DFL) == catch_pipe, "SIGPIPE handler is restored");

    free(password);
    free(command);
    test_file_path_free(auth_test_path);
}

/* Leave four slots below FD_SETSIZE for the first two pipes.  Only
   the pipe carrying the helper's errors should be out of range. */
static void
test_high_pipe(struct client *client)
{
    int *held, count = 0, fd;
    char *path, *command, *result;
    bool closed = true;

    if (getfdlimit() < FD_SETSIZE + 2) {
        skip("descriptor limit too low for a high pipe");
        return;
    }
    for (fd = FD_SETSIZE - 5; fd < FD_SETSIZE + 2; fd++)
        if (fcntl(fd, F_GETFD) >= 0) {
            skip("a descriptor needed for the pipe test is in use");
            return;
        }
    path = test_file_path("nnrpd/auth-test");
    if (path == NULL)
        bail("cannot find nnrpd/auth-test helper");
    basprintf(&command, "%s okay", path);
    held = xcalloc(FD_SETSIZE, sizeof(int));
    do {
        fd = dup(STDOUT_FILENO);
        if (fd < 0)
            sysbail("cannot reserve descriptors");
        held[count++] = fd;
    } while (fd < FD_SETSIZE - 5);

    alarm(10);
    errors_capture();
    result = auth_external(client, command, ".", NULL, NULL);
    errors_uncapture();
    alarm(0);
    for (fd = FD_SETSIZE - 4; fd < FD_SETSIZE + 2; fd++)
        if (fcntl(fd, F_GETFD) != -1 || errno != EBADF)
            closed = false;
    while (count > 0)
        close(held[--count]);
    free(held);
    ok(result == NULL && errors != NULL
           && strstr(errors, "pipe descriptor too high") != NULL && closed
           && access("input", F_OK) < 0 && errno == ENOENT,
       "high error pipe is closed without running the helper");
    free(result);
    free(errors);
    errors = NULL;
    free(command);
    test_file_path_free(path);
}

int
main(void)
{
    struct client *client;
    char *result;
    char long_user[1017 + 1];

    plan(14 * 6 + 4 + 2 * 3 + 4 + 3 + 4 + 1);

    client = client_new();

    test_external(client, "okay", "tester", NULL);
    test_external(client, "garbage", "tester", NULL);
    test_external(client, "full-lines", "tester", NULL);
    memset(long_user, 'x', sizeof(long_user) - 1);
    long_user[sizeof(long_user) - 1] = '\0';
    test_external(client, "split-crlf", long_user, NULL);
    test_external(client, "error", NULL,
                  "example.com auth: program error: This is an error\n");
    test_external(client, "interspersed", "tester",
                  "example.com auth: program error: This is an error\n");
    test_external(client, "empty", NULL, NULL);
    test_external(client, "empty-error", NULL,
                  "example.com auth: program exited with status 1\n");
    test_external(client, "okay-error", NULL,
                  "example.com auth: program exited with status 1\n");
    test_external(client, "signal", NULL,
                  "example.com auth: program caught signal 1\n");
    test_external(client, "newline", "tester", NULL);
    test_external(client, "partial", "tester", NULL);
    test_external(client, "partial-close", "tester", NULL);
    test_external(client, "partial-error", NULL,
                  "example.com auth: program error: This is an error\n");

    test_timeout(client);

    errors_capture();
    result = auth_external(client, "", ".", NULL, NULL);
    errors_uncapture();
    is_string(NULL, result, "empty external command returns no user");
    is_string("example.com auth: empty external command\n", errors,
              "empty external command is reported");
    free(errors);
    errors = NULL;

    errors_capture();
    result = auth_external(client, NULL, ".", NULL, NULL);
    errors_uncapture();
    is_string(NULL, result, "null external command returns no user");
    is_string("example.com auth: empty external command\n", errors,
              "null external command is reported");
    free(errors);
    errors = NULL;

    test_fd_reuse(client, "empty-error");
    test_fd_reuse(client, "signal");

    test_too_long(client);
    test_early_exit(client);
    test_high_pipe(client);

    free(client);
    return 0;
}
