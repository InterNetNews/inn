/*
**  Rebuild dbz file for history db.
*/

#include "portable/system.h"

#include <ctype.h>
#include <errno.h>
#include <sys/stat.h>
#include <syslog.h>

#include "inn/dbz.h"
#include "inn/innconf.h"
#include "inn/libinn.h"
#include "inn/messages.h"
#include "inn/newsuser.h"
#include "inn/paths.h"
#include "inn/qio.h"
#include "inn/storage.h"

/* FIXME: once we figure out how to integrate this stuff with the
 * history API this external visibility of internal voodoo should
 * go */
#define HIS_FIELDSEP '\t'

static char *TextFile = NULL;
static char *HISTORY = NULL;

static void Usage(void) __attribute__((__noreturn__));

/*
**  Remove the DBZ files for the specified base text file.
*/
static void
RemoveDBZFiles(const char *base)
{
    static const char *const suffixes[] = {
        ".dir",
#ifdef DO_TAGGED_HASH
        ".pag",
#else
        ".index",
        ".hash",
#endif
    };
    size_t i;

    for (i = 0; i < ARRAY_SIZE(suffixes); i++) {
        char *path = concat(base, suffixes[i], (char *) 0);
        if (unlink(path) < 0 && errno != ENOENT)
            syswarn("cannot unlink %s", path);
        free(path);
    }
}


/*
**  Count lines in the history text.  A long-winded way of saying "wc -l"
*/
static off_t
Countlines(void)
{
    QIOSTATE *qp;
    off_t count;

    /* Open the text file. */
    qp = QIOopen(TextFile);
    if (qp == NULL)
        sysdie("cannot open %s", TextFile);

    /* Loop through all lines in the text file, including overlong ones. */
    count = 0;
    while (QIOread(qp) != NULL || QIOtoolong(qp))
        count++;
    if (QIOerror(qp))
        sysdie("cannot read %s near line %lu", TextFile,
               (unsigned long) count);

    QIOclose(qp);
    return count;
}


/*
**  Check that a history line starts with a hash in brackets, followed by the
**  field separator.
*/
static bool
ValidLine(const char *line)
{
    size_t i;

    if (*line++ != '[')
        return false;
    for (i = 0; i < sizeof(HASH) * 2; i++)
        if (!isxdigit((unsigned char) *line++))
            return false;
    return line[0] == ']' && line[1] == HIS_FIELDSEP;
}


/*
**  Open the new index and return the temporary link to remove, if any.
*/
static char *
OpenDBZ(off_t size, bool IgnoreOld, bool stage)
{
    const char *p;
    char *temp = NULL;
    dbzoptions opt;

    /* If using the standard history file, force DBZ to use history.n. */
    if (stage) {
        temp = concat(HISTORY, ".n", (char *) 0);
        if (link(HISTORY, temp) < 0)
            sysdie("cannot create temporary link to %s", temp);
        p = temp;
    } else {
        p = TextFile;
    }
    /* Open the new database, using the old file if desired and possible. */
    dbzgetoptions(&opt);
    opt.pag_incore = INCORE_MEM;
#ifndef DO_TAGGED_HASH
    opt.exists_incore = INCORE_MEM;
#endif
    dbzsetoptions(opt);
    if (IgnoreOld) {
        RemoveDBZFiles(p);
        if (!dbzfresh(p, dbzsize(size))) {
            syswarn("cannot do dbzfresh");
            if (temp != NULL)
                unlink(temp);
            exit(1);
        }
    } else {
        /* Overwrite the configured index in place.  For other pathnames,
           remove stale output only after dbzagain has read the old index. */
        if (!dbzagain_prepare(
                p, HISTORY, strcmp(p, HISTORY) == 0 ? NULL : RemoveDBZFiles)) {
            syswarn("cannot do dbzagain");
            if (temp != NULL)
                unlink(temp);
            exit(1);
        }
    }
    return temp;
}


/*
**  Rebuild the DBZ file from the text file.
*/
static void
Rebuild(off_t size, bool IgnoreOld, bool stage)
{
    QIOSTATE *qp;
    char *p;
    off_t count;
    off_t where;
    HASH key;
    char *temp = NULL;
    bool opened = false;

    /* If we are ignoring the old database and the user didn't specify a table
       size, determine one ourselves from the size of the text history file.
       Note that this will still use the defaults in dbz if the text file is
       empty, since size will still be left set to 0. */
    if (IgnoreOld == true && size == 0) {
        size = Countlines();
        size += (size / 10);
        if (size > 0)
            warn("no size specified, using %lu", (unsigned long) size);
    }

    /* Open the text file. */
    qp = QIOopen(TextFile);
    if (qp == NULL)
        sysdie("cannot open %s", TextFile);

    /* Loop through all lines in the text file.  Skip malformed ones so that
       the other articles can still be found. */
    count = 0;
    for (where = QIOtell(qp);; where = QIOtell(qp)) {
        p = QIOread(qp);
        if (p == NULL && !QIOtoolong(qp))
            break;
        count++;
        if (p == NULL) {
            warn("line %lu is too long, skipping", (unsigned long) count);
            continue;
        }
        if (!ValidLine(p)) {
            warn("line %lu is malformed, skipping: %.40s",
                 (unsigned long) count, p);
            continue;
        }

        /* Leave the old index alone until we have a line to index. */
        if (!opened) {
            temp = OpenDBZ(size, IgnoreOld, stage);
            opened = true;
        }
        p[sizeof(HASH) * 2 + 2] = '\0';
        key = TextToHash(p + 1);
        switch (dbzstore(key, where)) {
        case DBZSTORE_EXISTS:
            warn("duplicate message ID %s in history text", p);
            break;
        case DBZSTORE_ERROR:
            syswarn("cannot store %s", p);
            if (temp != NULL)
                unlink(temp);
            exit(1);
        default:
            break;
        }
    }
    if (QIOerror(qp)) {
        syswarn("cannot read %s near line %lu", TextFile,
                (unsigned long) count);
        if (temp != NULL)
            unlink(temp);
        exit(1);
    }

    /* An empty file is normal at installation.  QIO also returns no
       lines for a file containing only an unterminated final line. */
    if (!opened) {
        struct stat st;

        if (fstat(QIOfileno(qp), &st) < 0)
            sysdie("cannot stat %s", TextFile);
        if (count > 0 || st.st_size != 0) {
            QIOclose(qp);
            die("no valid history lines in %s", TextFile);
        }
        temp = OpenDBZ(size, IgnoreOld, stage);
    }

    /* Close files. */
    QIOclose(qp);
    if (!dbzclose()) {
        syswarn("cannot close history");
        if (temp != NULL)
            unlink(temp);
        exit(1);
    }

    if (temp != NULL) {
        unlink(temp);
        free(temp);
    }
}

static void
Usage(void)
{
    fprintf(stderr, "Usage: makedbz [-f histfile] [-s numlines] [-i] [-o]\n");
    exit(1);
}


int
main(int argc, char **argv)
{
    bool Overwrite;
    bool IgnoreOld;
    off_t size = 0;
    int i;
    char *qualified = NULL;
    bool stage;

    umask(NEWSUMASK);
    /* First thing, set up logging and our identity. */
    openlog("makedbz", L_OPENLOG_FLAGS | LOG_PID, LOG_INN_PROG);
    message_program_name = "makedbz";

    /* Set defaults. */
    if (!innconf_read(NULL))
        exit(1);
    IgnoreOld = false;
    Overwrite = false;

    while ((i = getopt(argc, argv, "s:iof:")) != EOF) {
        switch (i) {
        default:
            Usage();
        case 'f':
            TextFile = optarg;
            break;
        case 's':
            size = atol(optarg);
            IgnoreOld = true;
            break;
        case 'o':
            Overwrite = true;
            break;
        case 'i':
            IgnoreOld = true;
            break;
        }
    }

    argc -= optind;
    if (argc) {
        Usage();
    }

    HISTORY = concatpath(innconf->pathhistory, INN_PATH_HISTORY);
    if (TextFile == NULL)
        TextFile = HISTORY;
    /* An explicit bare -f history rebuilds in place. Compare before
       qualifying it so only the configured path selects history.n. */
    stage = !Overwrite && strcmp(TextFile, HISTORY) == 0;
    if (*TextFile == '\0' || TextFile[strlen(TextFile) - 1] == '/')
        die("history path '%s' has no filename", TextFile);
    if (strchr(TextFile, '/') == NULL) {
        qualified = concatpath(innconf->pathhistory, TextFile);
        TextFile = qualified;
    }

    /* Change to the runasuser user and runasgroup group if necessary. */
    ensure_news_user_grp(true, true);

    Rebuild(size, IgnoreOld, stage);
    free(qualified);
    free(HISTORY);
    closelog();
    exit(0);
}
