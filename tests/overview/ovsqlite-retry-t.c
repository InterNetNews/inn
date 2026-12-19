/* Test the listener and transaction deadlines with a controlled clock. */

#include "portable/system.h"
#include "portable/clock.h"
#include "portable/socket.h"
#ifdef HAVE_SYS_SELECT_H
#    include <sys/select.h>
#endif
#ifdef HAVE_SYS_TIME_H
#    include <sys/time.h>
#endif
#ifdef HAVE_SQLITE3
#    include <sqlite3.h>
#endif

#define LIBTEST_NEW_FORMAT 1
#include "tap/basic.h"

#ifdef HAVE_SQLITE3

static struct timeval tick = {20, 850000};
static int failure;

/* Let begin_transaction run without a database. */
static int
step_done(sqlite3_stmt *stmt UNUSED)
{
    return SQLITE_DONE;
}

static int
fail_accept(int fd UNUSED, struct sockaddr *addr UNUSED, socklen_t *len UNUSED)
{
    errno = failure;
    return -1;
}

static int record_wait(int, fd_set *, fd_set *, fd_set *, struct timeval *);
int server_main(int, char **);

#    undef accept
#    undef select
#    define accept             fail_accept
#    define select             record_wait
#    define inn_deadline_now() tick
#    define sqlite3_step       step_done
#    define main               server_main
#    include "../../storage/ovsqlite/ovsqlite-server.c"
#    undef main
#    undef sqlite3_step
#    undef inn_deadline_now
#    undef select
#    undef accept

static bool listening, serving;
static long wait_ms;

/* Stop after the first select.  No real transaction needs committing. */
static int
record_wait(int nfds UNUSED, fd_set *reads, fd_set *writes,
            fd_set *except UNUSED, struct timeval *tv)
{
    listening = FD_ISSET(listensock, reads);
    serving = FD_ISSET(4, reads) && FD_ISSET(5, writes);
    wait_ms = tv == NULL ? -1 : tv->tv_sec * 1000 + tv->tv_usec / 1000;
    terminating = 1;
    in_transaction = false;
    return 0;
}

static void
check_wait(bool listen, long ms, const char *message)
{
    terminating = 0;
    mainloop();
    ok(serving && listening == listen && wait_ms == ms, "%s", message);
}

int
main(void)
{
    static const struct {
        int error;
        const char *message;
    } resource_errors[] = {
        {EMFILE,  "process descriptor exhaustion pauses the listener"},
        {ENFILE,  "system descriptor exhaustion pauses the listener" },
        {ENOBUFS, "socket buffer exhaustion pauses the listener"     },
        {ENOMEM,  "memory exhaustion pauses the listener"            },
    };
    size_t i;

    plan(10 + count_request_codes);
    for (i = 0; i < count_request_codes; i++)
        ok(dispatch[i] != NULL, "request %zu has a handler", i);

    alarm(10);
    message_handlers_warn(0);
    listensock = 3;
    maxsock = 5;
    FD_ZERO(&read_fds);
    FD_ZERO(&write_fds);
    FD_SET(listensock, &read_fds);
    FD_SET(4, &read_fds);
    FD_SET(5, &write_fds);

    failure = EAGAIN;
    handle_accept();
    check_wait(true, -1, "empty queue leaves the listener enabled");
    for (i = 0; i < ARRAY_SIZE(resource_errors); i++) {
        next_accept = (struct timeval) {0, 0};
        failure = resource_errors[i].error;
        handle_accept();
        check_wait(false, 1000, resource_errors[i].message);
    }

    /* Keep deadline checks independent of the last resource error. */
    next_accept = timeval_sum(tick, (struct timeval) {1, 0});
    transaction_time_limit = (struct timeval) {0, 400000};
    begin_transaction();
    check_wait(false, 400, "transaction deadline precedes the retry");
    transaction_time_limit = (struct timeval) {1, 600000};
    begin_transaction();
    check_wait(false, 1000, "retry precedes a later transaction deadline");
    wal_active = true;
    begin_transaction();
    check_wait(false, 250, "WAL idle deadline precedes both");

    tick = timeval_sum(tick, (struct timeval) {0, 750000});
    check_wait(false, 250, "waking up does not restart the pause");
    tick = timeval_sum(tick, (struct timeval) {0, 250000});
    check_wait(true, -1, "listener resumes at the deadline");
    return 0;
}

#else

int
main(void)
{
    skip_all("SQLite support not compiled");
}

#endif
