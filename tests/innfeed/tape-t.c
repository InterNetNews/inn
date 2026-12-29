/* Check innfeed backlog rotation and reopening after the last close. */

#define LIBTEST_NEW_FORMAT 1

#include "portable/system.h"
#include "portable/clock.h"

#include "inn/innconf.h"
#include "tap/basic.h"

static struct timeval elapsed;

#define inn_deadline_now() elapsed
#include "../../innfeed/tape.c"
#undef inn_deadline_now

/* Compare the next article with the expected Message-ID, or NULL if the
   backlog should still be waiting for rotation. */
static void
check_article(Tape tape, time_t seconds, const char *expected)
{
    Article article;

    elapsed.tv_sec = seconds;
    article = getArticle(tape);
    is_string(expected, article == NULL ? NULL : artMsgId(article),
              "expect %s at %ld elapsed seconds",
              expected == NULL ? "no article" : expected, (long) seconds);
    delArticle(article);
}

int
main(void)
{
    char *config, *root;
    Tape tape;
    FILE *file;

    plan(9);
    config = test_file_path("data/etc/inn.conf");
    if (config == NULL || !innconf_read(config))
        bail("cannot read test inn.conf");
    test_file_path_free(config);
    message_handlers_notice(0);
    root = test_tmpdir();
    tapeDirectory = concat(root, "/tape-XXXXXX", (const char *) 0);
    if (mkdtemp(tapeDirectory) == NULL)
        sysbail("cannot create backlog directory");

    /* Use the default tape settings without loading a peer configuration. */
    talkToSelf = true;
    rotatePeriod = 10;
    PrivateTime = 10000;
    tape = newTape("peer", false);
    if (tape == NULL || tape->outFp == NULL)
        bail("cannot open backlog");
    tapeTakeArticle(tape, newArticle("queued", "<queued@example.org>"));

    /* A zero start time must not trigger another startup scan. The file
       supplied by the operator should wait for the next explicit check. */
    file = fopen(tape->handFilename, "w");
    if (file == NULL || fputs("manual <manual@example.org>\n", file) == EOF
        || fclose(file) != 0)
        sysbail("cannot write manual backlog");

    PrivateTime += 3600;
    check_article(tape, 10, NULL);
    PrivateTime = 1000;
    check_article(tape, 11, "<queued@example.org>");
    tapesSetCheckNew();
    check_article(tape, 21, NULL);
    check_article(tape, 22, "<manual@example.org>");
    check_article(tape, 22, NULL);

    delTape(tape);
    /* Closing the last peer releases the global tape list.  Restoring it
       must allocate a new list and reopen the backlog. */
    tape = newTape("peer", false);
    ok(tape != NULL && tape->outFp != NULL, "reopen the last backlog");
    if (tape == NULL || tape->outFp == NULL)
        bail("cannot reopen backlog");
    tapeTakeArticle(tape, newArticle("restored", "<restored@example.org>"));
    check_article(tape, 33, "<restored@example.org>");
    check_article(tape, 33, NULL);
    delTape(tape);

    tape = newTape("other", false);
    ok(tape != NULL && tape->outFp != NULL,
       "open another peer after closing the last backlog again");
    delTape(tape);
    rmdir(tapeDirectory);
    test_tmpdir_free(root);
    innconf_free(innconf);
    return 0;
}
