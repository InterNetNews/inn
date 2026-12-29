/*
**  Test suite for the Path header field of a feed line written by SITEsend.
**
**  ARTpost marks a parsed cluster hop with Hassamecluster and records the
**  offset after its delimiter in PathFirstHopLength.  The feed writer must
**  check that offset before using it.  This test deliberately sets the flag
**  and offset for a shorter Path body, even though the current parser does
**  not produce that inconsistent state.
**
**  Each case runs in a child process so that a crash or a sanitizer abort
**  from an out-of-bounds copy is reported as a failed test instead of ending
**  the whole test program.
*/

#include "portable/system.h"

#include <sys/wait.h>

#include "inn/buffer.h"
#include "inn/libinn.h"
#define LIBTEST_NEW_FORMAT 1
#include "tap/basic.h"

#include "../../innd/innd.h"

#define CLUSTER  "cluster"
#define PATHHOST "pathhost"
#define MSGID    "<1@example.com>"

/* The result of one case: how the child ended and what it wrote. */
struct result {
    /* The child exited (rather than being killed by a signal). */
    bool exited;
    /* Its exit status, or the signal that ended it. */
    int code;
    /* How many bytes of a feed line it wrote. */
    size_t count;
    /* The feed line it built, empty if none. */
    char line[256];
};

/* Set the globals that innd.c sets up from the cluster and pathhost
   parameters of inn.conf (pathalias is not set). */
static void
initialize(void)
{
    Path.used = strlen(PATHHOST) + 1;
    Path.size = Path.used + 1;
    Path.data = xmalloc(Path.size);
    snprintf(Path.data, Path.size, "%s!", PATHHOST);
    Pathalias.used = 0;
    Pathalias.data = NULL;
    Pathcluster.used = strlen(CLUSTER) + 1;
    Pathcluster.size = Pathcluster.used + 1;
    Pathcluster.data = xmalloc(Pathcluster.size);
    snprintf(Pathcluster.data, Pathcluster.size, "%s!", CLUSTER);
}

/* Build the feed line of a file feed with the flags "Pm" (Path and
   Message-ID) for an article whose Path header field is value, with
   Hassamecluster set as given, and write it to fd.  The values are
   duplicated so that each is a heap block of exactly its own size, plus the
   terminating nul that the header parser leaves after it; a copy that
   starts or ends outside of it is then caught by a sanitizer. */
static void
build_line(const char *value, bool samecluster, int fd)
{
    SITE site;
    ARTDATA *data;
    HDRCONTENT *hc;
    char *path, *msgid;
    ssize_t status;

    data = xcalloc(1, sizeof(ARTDATA));
    hc = data->HdrContent;
    path = xstrdup(value);
    msgid = xstrdup(MSGID);
    HDR(HDR__PATH) = path;
    HDR_LEN(HDR__PATH) = strlen(path);
    HDR(HDR__MESSAGE_ID) = msgid;
    HDR_LEN(HDR__MESSAGE_ID) = strlen(msgid);
    data->Hassamepath = false;
    data->AddAlias = false;
    data->Hassamecluster = samecluster;
    data->PathFirstHopLength = Pathcluster.used;

    memset(&site, 0, sizeof(site));
    site.Name = "test";
    site.Type = FTfile;
    site.Buffered = true;
    site.Flushpoint = 16 * 1024;
    strlcpy(site.FileFlags, "Pm", sizeof(site.FileFlags));
    buffer_resize(&site.Buffer, 1024);

    SITEsend(&site, data);

    status = write(fd, site.Buffer.data + site.Buffer.used, site.Buffer.left);
    if (status != (ssize_t) site.Buffer.left)
        _exit(2);
}

/* Run build_line in a child process and collect what it wrote and how it
   ended. */
static void
run_case(const char *value, bool samecluster, struct result *result)
{
    int fds[2], status;
    ssize_t count;
    pid_t child;

    memset(result, 0, sizeof(*result));
    if (pipe(fds) < 0)
        sysbail("cannot create pipe");
    fflush(stdout);
    fflush(stderr);
    child = fork();
    if (child < 0)
        sysbail("cannot fork");
    if (child == 0) {
        close(fds[0]);
        alarm(30);
        build_line(value, samecluster, fds[1]);
        _exit(0);
    }
    close(fds[1]);
    count = read(fds[0], result->line, sizeof(result->line) - 1);
    if (count > 0) {
        result->count = count;
        result->line[count] = '\0';
    }
    close(fds[0]);
    if (waitpid(child, &status, 0) < 0)
        sysbail("cannot wait for child");
    if (WIFEXITED(status)) {
        result->exited = true;
        result->code = WEXITSTATUS(status);
    } else if (WIFSIGNALED(status)) {
        result->code = WTERMSIG(status);
    }
}

/* Check one case: the child must exit with status 0 and the line must be
   the expected one.  Produces two test results. */
static void
check_case(const char *what, const char *value, bool samecluster,
           const char *expected)
{
    struct result result;
    char hex[20 * 3 + 1] = "";
    size_t i;

    run_case(value, samecluster, &result);
    if (!result.exited)
        diag("%s: child ended with signal %d", what, result.code);
    else if (result.code != 0)
        diag("%s: child exited with status %d", what, result.code);
    if (strcmp(expected, result.line) != 0) {
        for (i = 0; i < result.count && i < 20; i++)
            snprintf(hex + 3 * i, sizeof(hex) - 3 * i, " %02x",
                     (unsigned int) (unsigned char) result.line[i]);
        diag("%s: child wrote %lu bytes, the first ones are:%s", what,
             (unsigned long) result.count, hex);
    }
    ok(result.exited && result.code == 0, "%s: child exits cleanly", what);
    is_string(expected, result.line, "%s: feed output", what);
}

int
main(void)
{
    plan(6);
    initialize();

    /* A normal Path with the cluster prefix: the prefix is replaced by the
       cluster and the local pathhost. */
    check_case("normal cluster prefix", CLUSTER "!a!b", true,
               CLUSTER "!" PATHHOST "!a!b " MSGID "\n");

    /* A Path that is just the cluster prefix: nothing is left to copy. */
    check_case("prefix only", CLUSTER "!", true,
               CLUSTER "!" PATHHOST "! " MSGID "\n");

    /* A Path that is just the cluster name, one byte shorter than the
       prefix, with Hassamecluster set by an older ARTpost.  The length
       check in SITEwritefromflags does not take the prefix then, and the
       whole field is copied. */
    check_case("name only", CLUSTER, true,
               CLUSTER "!" PATHHOST "!" CLUSTER " " MSGID "\n");

    return 0;
}
