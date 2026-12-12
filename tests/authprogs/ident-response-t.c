/* Tests for parsing of ident server responses by the ident resolver. */

#define LIBTEST_NEW_FORMAT 1

#include "portable/system.h"

#include "portable/socket.h"
#include <errno.h>
#include <signal.h>
#include <sys/wait.h>

#include "inn/libinn.h"
#include "inn/messages.h"
#include "inn/network.h"
#include "tap/basic.h"

/* Paths to the uninstalled ident resolver and its fragmented-read variant. */
static const char ident[] = "../../authprogs/ident";
static const char ident_test[] = "./ident-test";

/*
**  Run the ident resolver against a fake ident server on 127.0.0.1 that
**  answers the query with reply (length bytes).  Store the combined stdout
**  and stderr of the resolver in output and return its exit status, or -1
**  if it did not exit normally.
*/
static int
run_ident(const char *program, const char *reply, size_t length, char *output,
          size_t size)
{
    int fd, conn, status;
    int input[2], out[2];
    struct sockaddr_in sin;
    socklen_t sinlen;
    unsigned short port;
    char portbuf[16], query[256];
    size_t got;
    ssize_t n;
    pid_t child;
    FILE *infile;

    /* Bound the whole exchange, including accept, reads, and waitpid. */
    alarm(30);
    fd = network_bind_ipv4(SOCK_STREAM, "127.0.0.1", 0);
    if (fd < 0)
        sysbail("cannot bind");
    if (listen(fd, 1) < 0)
        sysbail("cannot listen");
    sinlen = sizeof(sin);
    if (getsockname(fd, (struct sockaddr *) &sin, &sinlen) < 0)
        sysbail("cannot get socket name");
    port = ntohs(sin.sin_port);
    snprintf(portbuf, sizeof(portbuf), "%hu", port);

    if (pipe(input) < 0 || pipe(out) < 0)
        sysbail("cannot create pipe");
    child = fork();
    if (child < 0)
        sysbail("cannot fork");
    if (child == 0) {
        close(fd);
        if (dup2(input[0], 0) < 0 || dup2(out[1], 1) < 0
            || dup2(out[1], 2) < 0)
            _exit(127);
        close(input[1]);
        close(out[0]);
        execl(program, program, "-p", portbuf, (char *) 0);
        _exit(127);
    }
    close(input[0]);
    close(out[1]);
    infile = fdopen(input[1], "w");
    if (infile == NULL)
        sysbail("cannot fdopen");
    fprintf(infile, "ClientHost: localhost\r\n");
    fprintf(infile, "ClientIP: 127.0.0.1\r\n");
    fprintf(infile, "ClientPort: 4242\r\n");
    fprintf(infile, "LocalIP: 127.0.0.1\r\n");
    fprintf(infile, "LocalPort: 11119\r\n");
    fprintf(infile, ".\r\n");
    if (fclose(infile) == EOF)
        sysbail("cannot flush output to ident");

    /* Answer one query, in a single write, then close. */
    conn = accept(fd, NULL, NULL);
    close(fd);
    if (conn >= 0) {
        got = 0;
        while (got < sizeof(query) - 1) {
            n = read(conn, query + got, 1);
            if (n <= 0 || query[got] == '\n')
                break;
            got++;
        }
        if (xwrite(conn, reply, length) < 0)
            diag("write to ident failed: %s", strerror(errno));
        close(conn);
    }

    got = 0;
    while (got < size - 1) {
        n = read(out[0], output + got, size - 1 - got);
        if (n <= 0)
            break;
        got += n;
    }
    output[got] = '\0';
    close(out[0]);
    if (waitpid(child, &status, 0) != child)
        sysbail("cannot wait for ident");
    alarm(0);
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

/* Print the resolver output as diagnostics, one line at a time. */
static void
show(const char *output)
{
    const char *p, *end;

    for (p = output; *p != '\0'; p = end) {
        end = strchr(p, '\n');
        if (end == NULL)
            end = p + strlen(p);
        diag("%.*s", (int) (end - p), p);
        if (*end == '\n')
            end++;
    }
}

int
main(void)
{
    char output[16 * 1024];
    const char *reply;
    char *longreply;
    int status;
    bool good;

    if (access("ident-response.t", F_OK) < 0)
        if (access("authprogs/ident-response.t", F_OK) == 0)
            if (chdir("authprogs") < 0)
                sysbail("cannot chdir to authprogs");
    if (access(ident, X_OK) < 0)
        sysbail("cannot execute %s", ident);
    if (access(ident_test, X_OK) < 0)
        sysbail("cannot execute %s", ident_test);
    signal(SIGPIPE, SIG_IGN);

    plan(18);

    /* An ordinary reply. */
    reply = "4242 , 11119 : USERID : UNIX : alice\r\n";
    status = run_ident(ident, reply, strlen(reply), output, sizeof(output));
    is_string("User:alice\r\n", output, "ordinary reply gives the user");
    is_int(0, status, "...and exit status 0");

    /* Whitespace before the colon after the response type. */
    reply = "4242 , 11119 : USERID  : UNIX : bob\r\n";
    status = run_ident(ident, reply, strlen(reply), output, sizeof(output));
    is_string("User:bob\r\n", output, "whitespace before colon is accepted");
    is_int(0, status, "...and exit status 0");

    /* No colon after a whitespace-terminated response type.  The bytes after
       the newline must not be parsed as the rest of the reply. */
    reply = "4242 , 11119 : USERID FOO\r\nX : Y : leaked \r\n";
    status = run_ident(ident, reply, strlen(reply), output, sizeof(output));
    good = (strstr(output, "User:") == NULL);
    ok(good, "missing colon gives no user");
    if (!good)
        show(output);
    good = (strstr(output, "malformed response") != NULL);
    ok(good, "...and is reported as malformed");
    if (!good)
        show(output);
    is_string("ident: malformed response \"4242 , 11119 : USERID FOO\" "
              "from ident server\n",
              output, "...with the complete malformed response context");
    is_int(1, status, "...and exit status 1");

    /* A USERID response without the operating-system delimiter. */
    reply = "4242 , 11119 : USERID : UNIX\r\n";
    status = run_ident(ident, reply, strlen(reply), output, sizeof(output));
    good = (strstr(output, "malformed response") != NULL);
    ok(good, "missing operating-system colon is reported as malformed");
    if (!good)
        show(output);
    is_int(1, status, "...and exit status 1");

    /* A reply longer than the resolver buffer without a newline. */
    longreply = bcalloc(4096, 1);
    memset(longreply, 'A', 4096);
    status = run_ident(ident, longreply, 4096, output, sizeof(output));
    free(longreply);
    good = (strstr(output, "User:") == NULL);
    ok(good, "overlong reply gives no user");
    if (!good)
        show(output);
    good = (strstr(output, "too long") != NULL);
    ok(good, "...and is reported as too long");
    if (!good)
        show(output);
    is_int(1, status, "...and exit status 1");

    /* A long malformed reply is abbreviated to fit nnrpd's log input. */
    longreply = bcalloc(1025, 1);
    reply = "4242 , 11119 : USERID ";
    memcpy(longreply, reply, strlen(reply));
    memset(longreply + strlen(reply), 'A', 1022 - strlen(reply));
    longreply[1022] = '\r';
    longreply[1023] = '\n';
    status = run_ident(ident, longreply, 1024, output, sizeof(output));
    free(longreply);
    good = (strlen(output) < 1024
            && strstr(output, "...\" from ident server") != NULL);
    ok(good, "long malformed response is abbreviated in diagnostics");
    if (!good)
        show(output);
    is_int(1, status, "...and exit status 1");

    /* Limit each read so the reply deterministically arrives in pieces. */
    reply = "4242 , 11119 : USERID : UNIX : split\r\n";
    status =
        run_ident(ident_test, reply, strlen(reply), output, sizeof(output));
    good = (strstr(output, "ident-test-read: active\n") != NULL);
    if (!good) {
        skip_block(3, "read wrapper was bypassed");
    } else {
        ok(true, "fragmented reply uses the read wrapper");
        good = (strstr(output, "User:split\r\n") != NULL);
        ok(good, "...and gives the user");
        if (!good)
            show(output);
        is_int(0, status, "...and exit status 0");
    }

    return 0;
}
