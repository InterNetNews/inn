/* Exercise listener handoff and the wait shared by the parent and workers. */

#include "portable/system.h"
#include "portable/socket.h"
#include <signal.h>
#ifdef HAVE_SYS_SELECT_H
#    include <sys/select.h>
#endif
#ifdef HAVE_SYS_TIME_H
#    include <sys/time.h>
#endif
#include "inn/timer.h"

#define LIBTEST_NEW_FORMAT 1
#include "tap/basic.h"

#ifdef HAVE_BDB

/* Berkeley DB 18 declares DB_STREAM members named read and write.  Parse its
   API before interposing those system calls below. */
#    include <db.h>

static unsigned long tick;
static pid_t notified;
static int failure;
static long wait_ms;
static bool attempted;
static int readers_after_wait = -1;
static int accepted_fd = -1;
static int closed_fd = -1;
static ssize_t io_result;
static int io_error;

static void update_readers(int);

static int
notify_child(pid_t pid, int sig UNUSED)
{
    notified = pid;
    return 0;
}

static int
fail_accept(int fd UNUSED, struct sockaddr *addr UNUSED, socklen_t *len UNUSED)
{
    attempted = true;
    if (accepted_fd >= 0)
        return accepted_fd;
    errno = failure;
    return -1;
}

static int
record_close(int fd)
{
    closed_fd = fd;
    return 0;
}

static ssize_t
fail_io(int fd UNUSED, void *buffer UNUSED, size_t length UNUSED)
{
    errno = io_error;
    return io_result;
}

static int
interrupt_wait(int nfds UNUSED, fd_set *reads UNUSED, fd_set *writes UNUSED,
               fd_set *except UNUSED, struct timeval *tv)
{
    wait_ms = tv->tv_sec * 1000 + tv->tv_usec / 1000;
    if (readers_after_wait >= 0) {
        update_readers(readers_after_wait);
        return 1;
    }
    errno = EINTR;
    return -1;
}

int server_main(int, char **);
#    undef accept
#    undef close
#    undef select
#    undef kill
#    define accept   fail_accept
#    define close    record_close
#    define read     fail_io
#    define select   interrupt_wait
#    define write    fail_io
#    define kill     notify_child
#    define TMRnow() tick
#    define main     server_main
#    include "../../frontends/ovdb_server.c"
#    undef main
#    undef TMRnow
#    undef kill
#    undef select
#    undef write
#    undef read
#    undef close
#    undef accept

/* Simulate a worker notification just as select reports a connection. */
static void
update_readers(int count)
{
    children[0].num = count;
    childsig(SIGUSR1);
}

static void
check_wait(bool worker, bool listen, long ms, const char *message)
{
    fd_set reads, writes;
    bool listening;

    FD_ZERO(&reads);
    FD_ZERO(&writes);
    FD_SET(listensock, &reads);
    if (worker) {
        FD_SET(4, &reads);
        FD_SET(5, &writes);
    }
    wait_ms = -1;
    wait_for_io(6, &reads, worker ? &writes : NULL);
    listening = FD_ISSET(listensock, &reads);
    ok(listening == listen && wait_ms == ms
           && (!worker || (FD_ISSET(4, &reads) && FD_ISSET(5, &writes))),
       "%s %s", worker ? "worker" : "parent", message);
}

static void
check_retry(bool worker)
{
    static const struct {
        int error;
        const char *message;
    } resource_errors[] = {
        {EMFILE,  "pauses after process descriptor exhaustion"},
        {ENFILE,  "pauses after system descriptor exhaustion" },
        {ENOBUFS, "pauses after socket buffer exhaustion"     },
        {ENOMEM,  "pauses after memory exhaustion"            },
    };
    size_t i;

    tick = 0;
    failure = EAGAIN;
    accept_client();
    check_wait(worker, true, SELECT_TIMEOUT * 1000,
               "keeps an empty queue enabled");
    for (i = 0; i < ARRAY_SIZE(resource_errors); i++) {
        accept_paused = false;
        failure = resource_errors[i].error;
        accept_client();
        check_wait(worker, false, 1000, resource_errors[i].message);
    }
    /* Keep the deadline checks independent of the last resource error. */
    accept_paused = true;
    accept_failed_at = 0;
    tick = 750;
    check_wait(worker, false, 250, "preserves the deadline across EINTR");
    tick = 1000;
    check_wait(worker, true, SELECT_TIMEOUT * 1000, "resumes at the deadline");
}

static void
check_group_length(uint32_t command, const char *name)
{
    struct reader reader;
    struct rs_cmd *cmd;
    int result;

    memset(&reader, 0, sizeof(reader));
    reader.fd = 7;
    reader.mode = MODE_READ;
    reader.state = STATE_READCMD;
    reader.buflen = sizeof(*cmd);
    reader.bufpos = reader.buflen;
    reader.buf = xcalloc(1, reader.buflen);
    cmd = reader.buf;
    cmd->what = command;
    cmd->grouplen = NNTP_MAXLEN_COMMAND + 1;
    closed_fd = -1;
    result = process_cmd(&reader);
    ok(result == 0 && reader.mode == MODE_CLOSED && reader.buf == NULL
           && closed_fd == reader.fd,
       "%s rejects an oversized group name", name);

    memset(&reader, 0, sizeof(reader));
    reader.fd = 7;
    reader.mode = MODE_READ;
    reader.state = STATE_READCMD;
    reader.buflen = sizeof(*cmd);
    reader.bufpos = reader.buflen;
    reader.buf = xcalloc(1, reader.buflen);
    cmd = reader.buf;
    cmd->what = command;
    cmd->grouplen = NNTP_MAXLEN_COMMAND;
    result = process_cmd(&reader);
    ok(result == 1 && reader.mode == MODE_READ
           && reader.state == STATE_READGROUP
           && reader.buflen == (int) sizeof(*cmd) + NNTP_MAXLEN_COMMAND,
       "%s accepts the maximum group name length", name);
    free(reader.buf);
}

static void
check_failed_io(void)
{
    struct reader reader;

    memset(&reader, 0, sizeof(reader));
    reader.fd = 8;
    reader.mode = MODE_READ;
    io_result = -1;
    io_error = EIO;
    closed_fd = -1;
    handle_read(&reader);
    ok(reader.mode == MODE_CLOSED && reader.buf == NULL && reader.bufpos == 0
           && closed_fd == reader.fd,
       "read error stops processing the closed connection");

    memset(&reader, 0, sizeof(reader));
    reader.fd = 9;
    reader.mode = MODE_WRITE;
    reader.buf = xmalloc(1);
    reader.buflen = 1;
    io_result = -1;
    io_error = EIO;
    closed_fd = -1;
    handle_write(&reader);
    ok(reader.mode == MODE_CLOSED && reader.buf == NULL && reader.bufpos == 0
           && closed_fd == reader.fd,
       "write error stops processing the closed connection");
}

int
main(void)
{
    static struct child table[3];

    plan(32);
    message_handlers_warn(0);
    children = table;
    children[0].pid = 123;
    children[0].num = 1;
    ovdb_conf.numrsprocs = 1;
    ovdb_conf.maxrsconn = 1;
    wholistens = -1;
    choose_listener();
    ok(wholistens == -2 && notified == 0, "parent handles a full worker");
    listensock = 3;
    failure = EAGAIN;
    readers_after_wait = 1;
    handle_overflow();
    ok(attempted, "parent accepts when the worker is still full");

    attempted = false;
    updated = 0;
    readers_after_wait = 0;
    handle_overflow();
    readers_after_wait = -1;
    updated = 0;
    ok(!attempted, "parent leaves the queued connection for the worker");
    ok(wholistens == 0 && notified == 123, "worker resumes when a slot opens");
    children[0].num = 1;
    wholistens = -1;
    ovdb_conf.maxrsconn = 0;
    choose_listener();
    ok(wholistens == 0, "zero means unlimited");

    /* The second worker became idle after the first was chosen. */
    parent = 122;
    ovdb_conf.numrsprocs = 2;
    children[1].pid = 124;
    children[1].num = 0;
    numreaders = children[0].num;
    wholistens = 0;
    notified = 0;
    failure = EAGAIN;
    accept_reader(0);
    ok(wholistens == 0 && notified == 0,
       "worker keeps the listener when the queue is empty");

    accepted_fd = FD_SETSIZE;
    closed_fd = -1;
    accept_reader(0);
    is_int(FD_SETSIZE, closed_fd, "refused descriptor is closed");
    ok(numreaders == 1 && children[0].num == 1,
       "refused connection does not count as a reader");
    ok(wholistens == -1 && notified == parent,
       "worker hands back the listener after refusing a connection");
    choose_listener();
    ok(wholistens == 1 && notified == children[1].pid,
       "idle worker gets the next connection");
    accepted_fd = -1;

    check_group_length(CMD_GROUPSTATS, "GROUPSTATS");
    check_group_length(CMD_OPENSRCH, "OPENSRCH");
    check_group_length(CMD_ARTINFO, "ARTINFO");
    check_failed_io();

    check_retry(false);
    check_retry(true);
    return 0;
}

#else

int
main(void)
{
    skip_all("Berkeley DB support not compiled");
}

#endif
