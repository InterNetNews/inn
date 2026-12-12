/* Tests for malformed innd control replies over the named-pipe fallback. */

#define LIBTEST_NEW_FORMAT 1

#include "portable/system.h"

#include <arpa/inet.h>
#include <sys/wait.h>

#include "inn/inndcomm.h"
#include "inn/libinn.h"
#include "tap/basic.h"

/* Include the fallback implementation so its static descriptor is visible. */
#undef HAVE_UNIX_DOMAIN_SOCKETS
#undef INN_HAVE_UNIX_DOMAIN_SOCKETS
#define PORTABLE_SOCKET_H 1
#undef RECVorREAD
#define RECVorREAD(fd, p, s) read((fd), (p), (s))
#include "../../lib/inndcomm.c"

/* Run ICCcommand with reply bytes supplied through the named-pipe fallback. */
static int
run_reply(const void *reply, size_t length, bool allow_early_close,
          char **response)
{
    const char *args[] = {NULL};
    char *directory;
    char *root;
    char control[PATH_MAX];
    char pidfile[PATH_MAX];
    int child_status;
    pid_t child;
    int result;
    const char *failure;
    FILE *file;

    root = test_tmpdir();
    directory = concat(root, "/inndcomm-XXXXXX", (const char *) 0);
    if (mkdtemp(directory) == NULL)
        sysbail("cannot create test directory");
    snprintf(control, sizeof(control), "%s/%s", directory,
             INN_PATH_NEWSCONTROL);
    if (mkfifo(control, 0600) < 0 && errno != EEXIST)
        sysbail("cannot create control pipe");
    snprintf(pidfile, sizeof(pidfile), "%s/%s", directory, INN_PATH_SERVERPID);
    file = fopen(pidfile, "w");
    if (file == NULL)
        sysbail("cannot create PID file");
    fprintf(file, "%ld\n", (long) getpid());
    if (fclose(file) != 0)
        sysbail("cannot write PID file");
    innconf = xcalloc(1, sizeof(*innconf));
    innconf->pathrun = xstrdup(directory);
    if (ICCopen() < 0)
        sysbail("cannot open reply pipe");
    child = fork();
    if (child < 0)
        sysbail("cannot fork");
    if (child == 0) {
        char request[ICC_MAXLEN_COMMAND];
        int controlfd;
        int replyfd;

        alarm(10);
        controlfd = open(control, O_RDONLY);
        if (controlfd < 0 || read(controlfd, request, sizeof(request)) <= 0)
            _exit(1);
        close(controlfd);
        close(ICCfd);
        replyfd = open(ICCsockname, O_WRONLY);
        if (replyfd < 0 || xwrite(replyfd, reply, length) < 0)
            _exit(1);
        close(replyfd);
        _exit(0);
    }
    ICCsettimeout(10);
    result = ICCcommand(SC_STATUS, args, response);
    failure = ICCfailure;
    ICCclose();
    ICCfailure = failure;
    if (waitpid(child, &child_status, 0) != child)
        sysbail("cannot wait for child");
    if ((!WIFEXITED(child_status) || WEXITSTATUS(child_status) != 0)
        && !allow_early_close)
        bail("reply server failed");
    free(ICCsockname);
    ICCsockname = NULL;
    unlink(control);
    unlink(pidfile);
    free(innconf->pathrun);
    free(innconf);
    innconf = NULL;
    rmdir(directory);
    free(directory);
    test_tmpdir_free(root);
    return result;
}

int
main(void)
{
    unsigned char header[HEADER_SIZE];
    unsigned char *reply;
    char *response;
    ICC_MSGLENTYPE length;

    plan(10);
    alarm(10);

    memset(header, 0, sizeof(header));
    is_int(-1, run_reply(header, HEADER_SIZE - 1, false, NULL),
           "reply with an incomplete header is refused");
    is_string("read", ICCfailure, "...with the right failure");

    reply = bmalloc(HEADER_SIZE + 0xffff);
    reply[0] = ICC_PROTOCOL_1;
    length = htons(HEADER_SIZE - 1);
    memcpy(reply + sizeof(ICC_PROTOCOLTYPE), &length, sizeof(length));
    memset(reply + HEADER_SIZE, 'x', 0xffff);
    is_int(-1, run_reply(reply, HEADER_SIZE + 0xffff, true, NULL),
           "reply shorter than its header is refused");
    is_string("bad length", ICCfailure, "...with the right failure");
    free(reply);

    header[0] = 'z';
    length = htons(HEADER_SIZE);
    memcpy(header + sizeof(ICC_PROTOCOLTYPE), &length, sizeof(length));
    is_int(-1, run_reply(header, sizeof(header), false, NULL),
           "reply with the wrong protocol is refused");
    is_string("protocol mismatch", ICCfailure, "...with the right failure");

    reply = bmalloc(HEADER_SIZE + 1);
    reply[0] = ICC_PROTOCOL_1;
    length = htons(HEADER_SIZE + 2);
    memcpy(reply + sizeof(ICC_PROTOCOLTYPE), &length, sizeof(length));
    reply[HEADER_SIZE] = 'x';
    is_int(-1, run_reply(reply, HEADER_SIZE + 1, false, NULL),
           "reply with a short payload is refused");
    is_string("short read", ICCfailure, "...with the right failure");
    free(reply);

    reply = bmalloc(HEADER_SIZE + 4);
    reply[0] = ICC_PROTOCOL_1;
    length = htons(HEADER_SIZE + 4);
    memcpy(reply + sizeof(ICC_PROTOCOLTYPE), &length, sizeof(length));
    memcpy(reply + HEADER_SIZE, "0 ok", 4);
    response = NULL;
    is_int(0, run_reply(reply, HEADER_SIZE + 4, false, &response),
           "well-formed reply is accepted");
    is_string("0 ok", response, "...with its payload intact");
    free(response);
    free(reply);

    alarm(0);
    return 0;
}
