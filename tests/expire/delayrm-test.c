/* Inject removal-list errors into the real expireover lifecycle. */

#include "portable/system.h"

#include <fcntl.h>

#include "../../storage/ovinterface.h"
#include "inn/libinn.h"
#include "inn/messages.h"
#include "inn/ov.h"

static const char *failure;

static FILE *
open_tombstone(int fd, const char *mode)
{
    FILE *file = fdopen(fd, mode);

    if (file != NULL && strcmp(failure, "tombstone") == 0
        && setvbuf(file, NULL, _IONBF, 0) != 0)
        sysdie("cannot disable tombstone buffering");
    return file;
}

static bool
expire_group(char *group, int *lo, void *cookie,
             bool (*has_token)(void *, const char *))
{
    bool result;
    int fd;

    if (group != NULL && strcmp(group, "example.test") == 0
        && strcmp(failure, "early") == 0) {
        if (setvbuf(EXPunlinkfile, NULL, _IONBF, 0) != 0)
            sysdie("cannot disable output buffering");
    }
    if (group != NULL && strcmp(group, "example.config") == 0
        && (strcmp(failure, "early") == 0 || strcmp(failure, "late") == 0)) {
        /* Keep the descriptor allocated so later opens cannot reuse it.
           Buffered output discovers EBADF only at the final flush. */
        fd = open("/dev/null", O_RDONLY);
        if (fd < 0 || dup2(fd, fileno(EXPunlinkfile)) < 0)
            sysdie("cannot inject a removal-list write failure");
        close(fd);
    }
    if (group != NULL && strcmp(group, "example.config") == 0
        && strcmp(failure, "tombstone") == 0) {
        fd = open("/dev/null", O_RDONLY);
        if (fd < 0 || dup2(fd, fileno(OVtombstonefile)) < 0)
            sysdie("cannot inject a tombstone write failure");
        close(fd);
    }
    result = OVexpiregroup(group, lo, cookie, has_token);
    if (group != NULL && strcmp(group, "example.test") == 0
        && fflush(EXPunlinkfile) == EOF)
        sysdie("cannot flush first removal path");
    return result;
}

static void
close_overview(void)
{
    OVclose();
    if (strcmp(failure, "close") == 0) {
        if (fflush(EXPunlinkfile) == EOF || close(fileno(EXPunlinkfile)) < 0)
            sysdie("cannot inject a removal-list close failure");
    }
}

static int expireover_main(int, char **);

#define main          expireover_main
#define OVexpiregroup expire_group
#define OVclose       close_overview
#define fdopen        open_tombstone
#include "../../expire/expireover.c"
#undef fdopen
#undef OVclose
#undef OVexpiregroup
#undef main

int
main(int argc, char **argv)
{
    failure = getenv("INN_TEST_DELAYRM");
    if (failure == NULL)
        die("INN_TEST_DELAYRM must be set");
    alarm(30);
    return expireover_main(argc, argv);
}
