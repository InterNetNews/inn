/*
**  Test suite for the library routines sending commands to innd.
*/

#define LIBTEST_NEW_FORMAT 1

#include "portable/system.h"

#include "portable/socket.h"
#include <errno.h>
#include <sys/stat.h>

#ifdef HAVE_UNIX_DOMAIN_SOCKETS
#    include "portable/socket-unix.h"
#endif

#include "inn/fdflag.h"
#include "inn/innconf.h"
#include "inn/inndcomm.h"
#include "inn/libinn.h"
#include "inn/paths.h"
#include "tap/basic.h"

#ifndef HAVE_UNIX_DOMAIN_SOCKETS

int
main(void)
{
    skip_all("Unix-domain sockets not available");
    return 0;
}

#else

/* The directory used as pathrun during the test. */
#    define TEST_DIR    "inndcomm-tmp"

/* The longest encoded command ICCcommand() can send, including its protocol
   header but excluding the terminating nul byte used in memory. */
#    define MAX_MESSAGE ICC_MAXLEN_COMMAND

/* The length of an argument that can never fit in a message. */
#    define TOO_LONG    70000


/*
**  Create the socket on which innd would be listening for commands.  It is
**  non-blocking so as to be able to check that nothing has been sent.
*/
static int
server_socket(void)
{
    int fd;
    struct sockaddr_un server;

    fd = socket(AF_UNIX, SOCK_DGRAM, 0);
    if (fd < 0)
        sysbail("cannot create socket");
    memset(&server, 0, sizeof(server));
    server.sun_family = AF_UNIX;
    strlcpy(server.sun_path, TEST_DIR "/" INN_PATH_NEWSCONTROL,
            sizeof(server.sun_path));
    if (bind(fd, (struct sockaddr *) &server, SUN_LEN(&server)) < 0)
        sysbail("cannot bind socket");
    if (!fdflag_nonblocking(fd, true))
        sysbail("cannot set socket non-blocking");
    return fd;
}


/*
**  Send a command that must be refused because of its length, and check that
**  it is reported that way without anything being sent to the server.
*/
static void
test_too_long(int server, const char *args[], char *message, const char *what)
{
    int status, oerrno;

    errno = 0;
    status = ICCcommand(SC_NEWGROUP, args, NULL);
    oerrno = errno;
    is_int(-1, status, "command with %s fails", what);
    is_int(E2BIG, oerrno, "...with the right errno");
    is_string("command length", ICCfailure, "...and the right failure");
    ok(recv(server, message, MAX_MESSAGE, 0) < 0, "...and nothing is sent");
}


int
main(void)
{
    const char *args[4];
    char expected[64];
    char *message, *longarg, *p;
    int server, status;
    ssize_t count;
    size_t prefix, fit;
    FILE *F;
    ICC_PROTOCOLTYPE protocol;
    ICC_MSGLENTYPE length;

    plan(20);

    /* Use a private directory as pathrun.  The library checks that the
       process whose PID is in innd.pid is alive before sending a command, so
       pretend to be the server. */
    if (system("/bin/rm -rf " TEST_DIR) < 0)
        sysbail("cannot rm " TEST_DIR);
    if (mkdir(TEST_DIR, 0755) < 0)
        sysbail("cannot mkdir " TEST_DIR);
    innconf = xmalloc(sizeof(*innconf));
    memset(innconf, 0, sizeof(*innconf));
    innconf->pathrun = xstrdup(TEST_DIR);
    F = fopen(TEST_DIR "/" INN_PATH_SERVERPID, "w");
    if (F == NULL)
        sysbail("cannot create " TEST_DIR "/" INN_PATH_SERVERPID);
    fprintf(F, "%ld\n", (long) getpid());
    if (fclose(F) != 0)
        sysbail("cannot write " TEST_DIR "/" INN_PATH_SERVERPID);
    server = server_socket();
    message = xmalloc(MAX_MESSAGE + 1);
    longarg = xmalloc(TOO_LONG + 1);
    memset(longarg, 'a', TOO_LONG);
    longarg[TOO_LONG] = '\0';

    /* Nobody will send a reply, so do not wait for one. */
    is_int(0, ICCopen(), "ICCopen succeeds");
    ICCsettimeout(-1);

    /* A stale errno must not make a successful process check fail. */
    errno = ESRCH;

    /* An ordinary command.  The message begins with the name of the socket
       the reply should be sent to, whose length is needed below. */
    args[0] = "example.test";
    args[1] = "y";
    args[2] = "tester";
    args[3] = NULL;
    status = ICCcommand(SC_NEWGROUP, args, NULL);
    is_int(0, status, "live server is found with stale errno");
    count = recv(server, message, MAX_MESSAGE, 0);
    if (count <= (ssize_t) HEADER_SIZE)
        bail("short command not received");
    memcpy(&protocol, message, sizeof(protocol));
    memcpy(&length, message + sizeof(protocol), sizeof(length));
    is_int(ICC_PROTOCOL_1, protocol, "...with the right protocol version");
    is_int(count, ntohs(length), "...and the right length");
    message[count] = '\0';
    p = strchr(message + HEADER_SIZE, SC_SEP);
    if (p == NULL)
        bail("no separator in short command");
    prefix = p - (message + HEADER_SIZE) + 2;
    snprintf(expected, sizeof(expected), "%c%c%s%c%s%c%s", SC_NEWGROUP, SC_SEP,
             args[0], SC_SEP, args[1], SC_SEP, args[2]);
    is_string(expected, p + 1, "...and the right arguments");
    is_int((p + 1 - message) + strlen(expected), count,
           "...and nothing after them");

    /* An argument that does not fit, with other arguments after it and then
       as the last argument. */
    args[0] = longarg;
    test_too_long(server, args, message, "too long first argument");
    args[0] = "example.test";
    args[2] = longarg;
    test_too_long(server, args, message, "too long last argument");

    /* A command which is one byte too long. */
    args[0] = longarg;
    args[2] = "tester";
    fit = MAX_MESSAGE - HEADER_SIZE - prefix - 3 - strlen(args[1])
          - strlen(args[2]);
    longarg[fit + 1] = '\0';
    test_too_long(server, args, message, "one byte too many");

    /* The longest command that fits.  Not all systems allow so large a
       datagram to be sent, in which case the failure should be the one of
       sendto and not the one of the length check. */
    longarg[fit] = '\0';
    status = ICCcommand(SC_NEWGROUP, args, NULL);
    if (status == 0) {
        count = recv(server, message, MAX_MESSAGE + 1, 0);
        is_int(MAX_MESSAGE, count, "longest command is sent in full");
    } else {
        is_string("sendto", ICCfailure, "longest command is not refused");
    }

    is_int(0, ICCclose(), "ICCclose succeeds");

    close(server);
    free(longarg);
    free(message);
    if (system("/bin/rm -rf " TEST_DIR) < 0)
        sysbail("cannot rm " TEST_DIR);
    return 0;
}

#endif /* HAVE_UNIX_DOMAIN_SOCKETS */
