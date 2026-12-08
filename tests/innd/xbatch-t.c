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
#include "xbatch-io.h"

enum failure {
    NONE,
    CREATE,
    WRITE,
    CLOSE,
    RENAME
};
static enum failure fail_operation;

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

int
xbatch_test_rename(const char *from, const char *to)
{
    if (fail_operation == RENAME) {
        errno = EIO;
        return -1;
    }
    return rename(from, to);
}

/* Give the normal channel reader a complete batch, then collect every reply
   after closing the sending end.  Limit regular-file writes only during the
   reader call when checking cleanup after a failed write. */
static void
transfer(enum failure failure)
{
    static const char *const operations[] = {"", "create", "write", "close",
                                             "rename"};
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

    plan(17);
    alarm(30);
    config = test_file_path("data/etc/inn.conf");
    if (config == NULL || !innconf_read(config))
        bail("cannot read test inn.conf");
    test_file_path_free(config);
    message_handlers_notice(0);
    CHANsetup(32);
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
    ok(strlen(entry->d_name) > 2
           && strcmp(entry->d_name + strlen(entry->d_name) - 2, ".x") == 0,
       "completed batch has the spool suffix");
    path = concatpath(directory, entry->d_name);
    closedir(dir);
    stored = fopen(path, "r");
    if (stored == NULL)
        sysbail("cannot open completed batch");
    ok(fread(content, 1, sizeof(content), stored) == 4
           && memcmp(content, "test", 4) == 0,
       "completed batch contains the original bytes");
    fclose(stored);
    if (unlink(path) < 0)
        sysbail("cannot remove completed batch");
    free(path);

    transfer(WRITE);
    transfer(CLOSE);
    transfer(RENAME);
    ok(rmdir(directory) == 0,
       "failed transfers leave the spool directory empty");
    innconf->pathincoming = incoming;
    CHANshutdown();
    return 0;
}
