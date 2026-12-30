/* Create a group at specific points in the real expireover lifecycle. */

#include "portable/system.h"

#include <time.h>

#include "inn/history.h"
#include "inn/innconf.h"
#include "inn/libinn.h"
#include "inn/messages.h"
#include "inn/ov.h"
#include "inn/qio.h"
#include "inn/storage.h"

static const char *phase;

static void
add_record(const char *group, const char *text)
{
    char data[512];
    TOKEN token = TextToToken(text);

    if (!OVgroupadd((char *) group, 1, 0, (char *) "y"))
        die("cannot create %s", group);
    snprintf(data, sizeof(data),
             "Test\tuser@example.com\t6 Mar 2004 21:39:54 -0800\t"
             "<%s@example.com>\t\t100\t1\tXref: host %s:1",
             group, group);
    if (OVadd(token, data, strlen(data), time(NULL), 0) != OVADDCOMPLETED)
        die("cannot add overview to %s", group);
}

/* Like innd, replace active before adding the group to overview.  Waiting
   for the next second makes a cutoff recorded after this point too late
   to protect the new group.  The alarm bounds every wait in this helper. */
static void
create_group(void)
{
    FILE *file;
    time_t created;
    const char *token = getenv("INN_TEST_NEWGROUP_TOKEN");

    if (token == NULL)
        die("INN_TEST_NEWGROUP_TOKEN must be set");
    file = fopen("db/active.new", "w");
    if (file == NULL)
        sysdie("cannot create active.new");
    if (fputs("example.processed 0 1 y\nexample.created 1 1 y\n", file) < 0
        || fclose(file) != 0 || rename("db/active.new", "db/active") < 0)
        sysdie("cannot replace active");
    add_record("example.created", token);
    created = time(NULL);
    while (time(NULL) <= created)
        sleep(1);
    file = fopen("created", "w");
    if (file == NULL || fclose(file) != 0)
        sysdie("cannot record group creation");
}

static QIOSTATE *
open_active(const char *path)
{
    QIOSTATE *qp = QIOopen(path);

    if (qp != NULL && strcmp(phase, "open") == 0)
        create_group();
    return qp;
}

static bool
walk_history(struct history *history, const char *path, void *cookie,
             bool (*callback)(void *, const HASH *, time_t, time_t, time_t,
                              const TOKEN *))
{
    bool result = HISwalk(history, path, cookie, callback);

    if (strcmp(phase, "walk") == 0)
        create_group();
    return result;
}

static int expireover_main(int, char **);

#define main    expireover_main
#define QIOopen open_active
#define HISwalk walk_history
#include "../../expire/expireover.c"
#undef HISwalk
#undef QIOopen
#undef main

int
main(int argc, char **argv)
{
    TOKEN token;
    struct history *history;
    int count;

    alarm(30);
    if (argc > 1 && strcmp(argv[1], "setup") == 0) {
        if (argc != 4 || !innconf_read(NULL) || !OVopen(OV_READ | OV_WRITE))
            die("cannot set up overview");
        if (!OVgroupadd((char *) "example.processed", 1, 0, (char *) "y"))
            die("cannot create example.processed");
        add_record("example.forgotten", argv[2]);
        OVclose();
        history =
            HISopen("db/history", innconf->hismethod, HIS_CREAT | HIS_RDWR);
        token = TextToToken(argv[3]);
        if (history == NULL
            || !HISwrite(history, "<example.created@example.com>", time(NULL),
                         time(NULL), 0, &token)
            || !HISclose(history))
            die("cannot create history");
        return 0;
    }
    if (argc > 1 && strcmp(argv[1], "check") == 0) {
        if (argc != 3 || !innconf_read(NULL) || !OVopen(OV_READ | OV_WRITE))
            die("cannot open overview");
        count = -1;
        if (OVgroupstats(argv[2], NULL, NULL, &count, NULL))
            printf("count=%d\n", count);
        else
            puts("absent");
        if (OVgetartinfo(argv[2], 1, &token))
            puts(TokenToText(token));
        OVclose();
        return 0;
    }
    phase = getenv("INN_TEST_NEWGROUP");
    if (phase == NULL)
        die("INN_TEST_NEWGROUP must be set");
    return expireover_main(argc, argv);
}
