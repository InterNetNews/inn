/* Test storage and final replies for completed XBATCH transfers. */

#define LIBTEST_NEW_FORMAT 1

#include "portable/system.h"

#include <dirent.h>
#include <signal.h>
#include <sys/resource.h>
#include <sys/time.h>

#include "inn/innconf.h"
#include "tap/basic.h"

#include "../../innd/innd.h"
#include "fakeinnd.h"
#include "xbatch-io.h"

enum failure {
    NONE,
    CREATE,
    WRITE,
    CLOSE,
    DELIVER,
    COLLISION
};
static enum failure fail_operation;
static char *occupied;

int
xbatch_test_close(int fd)
{
    int result = close(fd);

    if (result == 0 && fail_operation == CLOSE) {
        errno = EIO;
        return -1;
    }
    return result;
}

/* Force a collision at the actual destination chosen by NCstorebatch. */
static bool
prepare_delivery(const char *to)
{
    if (fail_operation == DELIVER) {
        errno = EIO;
        return false;
    }
    if (fail_operation == COLLISION) {
        int fd = open(to, O_WRONLY | O_CREAT | O_EXCL, 0600);

        if (fd < 0 || xwrite(fd, "old", 3) != 3 || close(fd) < 0)
            sysbail("cannot create existing batch");
        occupied = xstrdup(to);
    }
    return true;
}

int
xbatch_test_link(const char *from, const char *to)
{
    if (!prepare_delivery(to))
        return -1;
    return link(from, to);
}

/* Exercise the same failure and collision paths with the old rename code. */
int
xbatch_test_rename(const char *from, const char *to)
{
    if (!prepare_delivery(to))
        return -1;
    return rename(from, to);
}

/* Keep the old timestamp-based naming deterministic in the regression test. */
time_t
xbatch_test_time(time_t *result)
{
    time_t now = 1796515200;

    if (result != NULL)
        *result = now;
    return now;
}

/* Give the normal channel reader a complete batch, then collect every reply
   after closing the sending end.  Limit regular-file writes only during the
   reader call when checking cleanup after a failed write. */
static void
transfer(enum failure failure)
{
    static const char *const operations[] = {"",      "create",  "write",
                                             "close", "deliver", "deliver"};
    int expected = failure == NONE ? NNTP_OK_XBATCH : NNTP_FAIL_XBATCH;
    CHANNEL *cp;
    struct rlimit saved, limit;
    int sockets[2];
    FILE *replies;
    char line[1024] = "";

    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) < 0)
        sysbail("cannot create socket pair");
    cp = NCcreate(sockets[0], false, true);
    cp->State = CSgetxbatch;
    cp->XBatchSize = 4;
    if (xwrite(sockets[1], "test", 4) < 0)
        sysbail("cannot send batch");
    if (failure == WRITE) {
        if (getrlimit(RLIMIT_FSIZE, &saved) < 0)
            sysbail("cannot get file size limit");
        limit = saved;
        limit.rlim_cur = 0;
        if (setrlimit(RLIMIT_FSIZE, &limit) < 0)
            sysbail("cannot limit file size");
    }
    fail_operation = failure;
    cp->Reader(cp);
    fail_operation = NONE;
    if (failure == WRITE && setrlimit(RLIMIT_FSIZE, &saved) < 0)
        sysbail("cannot restore file size limit");
    CHANclose(cp, "xbatch");

    replies = fdopen(sockets[1], "r");
    if (replies == NULL)
        sysbail("cannot read replies");
    ok(fgets(line, sizeof(line), replies) != NULL && atoi(line) == expected,
       "batch receives final status %d", expected);
    if (failure != NONE)
        ok(strstr(line, operations[failure]) != NULL, "reply identifies %s",
           operations[failure]);
    ok(fgets(line, sizeof(line), replies) == NULL && feof(replies),
       "only one final reply");
    fclose(replies);
}

/* Send two batches over one channel and check that both are retained. */
static void
test_unique_batches(const char *directory)
{
    CHANNEL *cp;
    DIR *dir;
    FILE *stored;
    struct dirent *entry;
    char content[8];
    char reply[128];
    char *path;
    int files = 0;
    int sockets[2];
    ssize_t reply_length;
    bool first = false;
    bool second = false;

    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) < 0)
        sysbail("cannot create socket pair");
    cp = NCcreate(sockets[0], false, true);

    cp->State = CSgetxbatch;
    cp->XBatchSize = 5;
    if (xwrite(sockets[1], "first", 5) < 0)
        sysbail("cannot send first batch");
    cp->Reader(cp);
    reply_length = read(sockets[1], reply, sizeof(reply) - 1);
    if (reply_length <= 0)
        bail("first batch received no reply");
    reply[reply_length] = '\0';
    if (atoi(reply) != NNTP_OK_XBATCH)
        bail("first batch was not acknowledged");

    cp->State = CSgetxbatch;
    cp->XBatchSize = 6;
    if (xwrite(sockets[1], "second", 6) < 0)
        sysbail("cannot send second batch");
    cp->Reader(cp);
    reply_length = read(sockets[1], reply, sizeof(reply) - 1);
    if (reply_length <= 0)
        bail("second batch received no reply");
    reply[reply_length] = '\0';
    if (atoi(reply) != NNTP_OK_XBATCH)
        bail("second batch was not acknowledged");

    CHANclose(cp, "xbatch unique");
    close(sockets[1]);
    dir = opendir(directory);
    if (dir == NULL)
        sysbail("cannot read spool directory");
    while ((entry = readdir(dir)) != NULL) {
        if (entry->d_name[0] == '.')
            continue;
        files++;
        path = concatpath(directory, entry->d_name);
        stored = fopen(path, "r");
        if (stored == NULL)
            sysbail("cannot open completed batch");
        memset(content, 0, sizeof(content));
        if (fread(content, 1, sizeof(content) - 1, stored) == 0
            && ferror(stored))
            sysbail("cannot read completed batch");
        fclose(stored);
        if (strcmp(content, "first") == 0)
            first = true;
        if (strcmp(content, "second") == 0)
            second = true;
        if (unlink(path) < 0)
            sysbail("cannot remove completed batch");
        free(path);
    }
    closedir(dir);
    is_int(2, files, "completed batches have distinct spool files");
    ok(first, "first batch is retained");
    ok(second, "second batch is retained");
}

int
main(void)
{
    char directory[] = "xbatch-XXXXXX";
    char no_directory[] = "/dev/null";
    char content[5] = "";
    char *config, *incoming, *path;
    DIR *dir;
    struct dirent *entry;
    FILE *stored;
    struct stat status;

    plan(25);
    alarm(30);
    config = test_file_path("data/etc/inn.conf");
    if (config == NULL || !innconf_read(config))
        bail("cannot read test inn.conf");
    test_file_path_free(config);
    message_handlers_notice(0);
    CHANsetup(test_channel_limit(32));
    if (mkdtemp(directory) == NULL || signal(SIGXFSZ, SIG_IGN) == SIG_ERR)
        sysbail("cannot set up spool test");
    incoming = innconf->pathincoming;
    innconf->pathincoming = no_directory;
    transfer(CREATE);
    innconf->pathincoming = directory;
    transfer(NONE);
    dir = opendir(directory);
    if (dir == NULL)
        sysbail("cannot read spool directory");
    while ((entry = readdir(dir)) != NULL)
        if (entry->d_name[0] != '.')
            break;
    if (entry == NULL)
        bail("completed batch missing");
    ok(strncmp(entry->d_name, "xbatch", 6) == 0
           && strlen(entry->d_name) == strlen("xbatchXXXXXX"),
       "rnews sees xbatch after stripping the six-character suffix");
    path = concatpath(directory, entry->d_name);
    closedir(dir);
    stored = fopen(path, "r");
    if (stored == NULL)
        sysbail("cannot open completed batch");
    ok(fread(content, 1, sizeof(content), stored) == 4
           && memcmp(content, "test", 4) == 0,
       "completed batch contains the original bytes");
    fclose(stored);
    ok(stat(path, &status) == 0 && (status.st_mode & 0777) == BATCHFILE_MODE,
       "completed batch has the configured mode");
    if (unlink(path) < 0)
        sysbail("cannot remove completed batch");
    free(path);

    test_unique_batches(directory);
    transfer(WRITE);
    transfer(CLOSE);
    transfer(DELIVER);
    transfer(COLLISION);
    if (occupied == NULL)
        bail("no destination selected for collision");
    stored = fopen(occupied, "r");
    if (stored == NULL)
        sysbail("cannot open existing batch");
    ok(fread(content, 1, sizeof(content), stored) == 3
           && memcmp(content, "old", 3) == 0,
       "delivery leaves the existing batch intact");
    fclose(stored);
    if (unlink(occupied) < 0)
        sysbail("cannot remove existing batch");
    free(occupied);
    ok(rmdir(directory) == 0,
       "failed transfers leave the spool directory empty");
    innconf->pathincoming = incoming;
    CHANshutdown();
    return 0;
}
