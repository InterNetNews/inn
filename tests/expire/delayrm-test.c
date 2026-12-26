/* Inject removal-list errors into the real expireover lifecycle. */

#include "portable/system.h"

#include <fcntl.h>

#include "inn/innconf.h"
#include "inn/libinn.h"
#include "inn/messages.h"
#include "inn/ov.h"

#include "../../storage/buffindexed/buffindexed.h"
#include "../../storage/ovinterface.h"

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
    if ((group != NULL && strcmp(group, "example.config") == 0
         && (strcmp(failure, "early") == 0 || strcmp(failure, "late") == 0))
        || (group == NULL && strcmp(failure, "purge") == 0)) {
        /* Keep the descriptor allocated so later opens cannot reuse it.
           Buffered output discovers EBADF only when it is flushed. */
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

/* Prepare and inspect real overview records for the retry test. */
static int
overview_command(int argc, char **argv)
{
    static const char *groups[] = {"example.test", "example.config",
                                   "example.config", "example.later"};
    static const int numbers[] = {1, 1, 2, 1};
    char data[512];
    char *overview;
    TOKEN token;
    OVADDRESULT result;
    bool purge = strcmp(argv[1], "setup-purge") == 0;
    int i;

    if (!innconf_read(NULL) || !OVopen(OV_READ | OV_WRITE))
        die("cannot open overview");
    if (strcmp(argv[1], "setup") == 0 || purge) {
        if (argc != 6)
            die("setup needs four storage tokens");
        for (i = 0; i < 4; i++) {
            if (numbers[i] == 1
                && !OVgroupadd((char *) groups[i], 1, 0, (char *) "y"))
                die("cannot create %s", groups[i]);
            snprintf(data, sizeof(data),
                     "Test\tuser@example.com\t6 Mar 2004 21:39:54 -0800\t"
                     "<retry-%d@example.com>\t\t100\t1\tXref: host %s:%d",
                     i, groups[i], numbers[i]);
            token = TextToToken(argv[i + 2]);
            if (purge && i == 3) {
                /* Insert an overview record missing Xref directly: OVadd
                   requires Xref to determine the destination group.  During
                   deleted-group purge this makes tradspool schedule token
                   cancellation for an unusable primary Xref entry. */
                *strstr(data, "\tXref:") = '\0';
                overview = concat("1\t", data, "\r\n", (char *) 0);
                result =
                    buffindexed_add(groups[i], numbers[i], token, overview,
                                    strlen(overview), 1120456320, 0);
                free(overview);
            } else {
                result = OVadd(token, data, strlen(data), 1120456320, 0);
            }
            if (result != OVADDCOMPLETED)
                die("cannot add overview for %s:%d", groups[i], numbers[i]);
        }
    } else {
        bool present;

        if (argc != 4)
            die("lookup needs a group and article number");
        present = OVgetartinfo(argv[2], atoi(argv[3]), &token);
        puts(present ? "present" : "absent");
    }
    OVclose();
    return 0;
}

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
    alarm(30);
    if (argc > 1
        && (strcmp(argv[1], "setup") == 0
            || strcmp(argv[1], "setup-purge") == 0
            || strcmp(argv[1], "lookup") == 0))
        return overview_command(argc, argv);
    failure = getenv("INN_TEST_DELAYRM");
    if (failure == NULL)
        die("INN_TEST_DELAYRM must be set");
    return expireover_main(argc, argv);
}
