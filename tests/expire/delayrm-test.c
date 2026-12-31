/* Inject removal errors into the real expireover lifecycle. */

#include "portable/system.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <time.h>

#include "inn/innconf.h"
#include "inn/libinn.h"
#include "inn/messages.h"
#include "inn/ov.h"
#include "inn/xmalloc.h"

#include "../../storage/buffindexed/buffindexed.h"
#include "../../storage/ovinterface.h"
#include "../../storage/tradindexed/tradindexed.h"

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
    if (group != NULL && strcmp(group, "example.test") == 0
        && IsToken(failure)) {
        /* Cache the old CAF's table of contents for RETR_STAT.  Block
           the subsequent write even when the test runs as root. */
        TOKEN token = TextToToken(failure);
        ARTHANDLE *art = SMretrieve(token, RETR_STAT);
        const char *path = "spool/timecaf-00/00/0000.CF";

        if (art == NULL)
            die("cannot cache CAF file");
        SMfreearticle(art);
        if (rename(path, "saved.CF") < 0 || mkdir(path, 0700) < 0)
            sysdie("cannot block CAF file");
    }
    result = OVexpiregroup(group, lo, cookie, has_token);
    if (group != NULL && strcmp(group, "example.test") == 0
        && EXPunlinkfile != NULL && fflush(EXPunlinkfile) == EOF)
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

/* Pad the Subject so that only the article number distinguishes a record
   that fits exactly from one that exceeds the method's limit. */
static void
add_crosspost(const char *token, const char *xref, int len,
              OVADDRESULT expected)
{
    char *data, *fields;
    OVADDRESULT result;

    fields = concat("\tuser@example.com\t6 Mar 2004 21:39:54 -0800\t"
                    "<example-1@example.com>\t\t100\t1\tXref: host ",
                    xref, (char *) 0);
    if (len <= 0 || (size_t) len < strlen(fields))
        die("invalid crosspost size");
    data = xmalloc(len);
    memset(data, 'x', len);
    memcpy(data + len - strlen(fields), fields, strlen(fields));
    result = OVadd(TextToToken(token), data, len, time(NULL) - 86400, 0);
    if (result != expected)
        die("unexpected OVadd result %d for %s", (int) result, xref);
    free(data);
    free(fields);
}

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
    if (strcmp(argv[1], "setup-crossposts") == 0) {
        int limit;

        if (argc != 9)
            die("setup-crossposts needs a limit and three token/Xref pairs");
        if (!OVgroupadd((char *) "example.test", 1, 0, (char *) "y")
            || !OVgroupadd((char *) "example.config", 1, 0, (char *) "y")
            || !OVgroupadd((char *) "example.later", 1, 0, (char *) "y"))
            die("cannot create crosspost groups");
        /* Allow for the article number (one or two digits), tab and CRLF. */
        limit = atoi(argv[2]);
        add_crosspost(argv[3], argv[4], limit == 0 ? 400 : limit - 4,
                      limit == 0 ? OVADDCOMPLETED : OVADDPARTIAL);
        add_crosspost(argv[5], argv[6], limit == 0 ? 400 : limit - 5,
                      OVADDCOMPLETED);
        /* Exercise skipped numbers far below either method's size limit. */
        add_crosspost(argv[7], argv[8], 400, OVADDCOMPLETED);
    } else if (strcmp(argv[1], "setup-legacy") == 0) {
        if (argc != 3)
            die("setup-legacy needs a storage token");
        /* Simulate records written by an older overchan.  Insert them
           directly so this still tests expiry after its parser changes. */
        for (i = 0; i < 2; i++) {
            int number = i == 0 ? 1 : 10;
            const char *group = i == 0 ? "example.test" : "example.config";

            snprintf(data, sizeof(data),
                     "%d\tTest\tuser@example.com\t"
                     "6 Mar 2004 21:39:54 -0800\t"
                     "<example-1@example.com>\t\t100\t1\t"
                     "Xref: host example.test:+1 example.config:+10\r\n",
                     number);
            result = tradindexed_add(group, number, TextToToken(argv[2]), data,
                                     strlen(data), 1120456320, 0);
            if (result != OVADDCOMPLETED)
                die("cannot add legacy overview for %s", group);
        }
    } else if (strcmp(argv[1], "setup") == 0 || purge) {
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
            || strcmp(argv[1], "setup-crossposts") == 0
            || strcmp(argv[1], "setup-legacy") == 0
            || strcmp(argv[1], "setup-purge") == 0
            || strcmp(argv[1], "lookup") == 0))
        return overview_command(argc, argv);
    failure = getenv("INN_TEST_DELAYRM");
    if (failure == NULL)
        die("INN_TEST_DELAYRM must be set");
    return expireover_main(argc, argv);
}
