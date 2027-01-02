/*
** Test that HISwalk and HISexpire skip damaged lines of a hisv6 history file
** and do not lose the entries after them.  Check that a failed output
** check stops expiry and resumes the server if needed.
*/

#define LIBTEST_NEW_FORMAT 1

#include "portable/system.h"

#include "inn/history.h"
#include "inn/inndcomm.h"
#include "inn/libinn.h"
#include "inn/messages.h"
#include "inn/storage.h"
#include "tap/basic.h"

/* More than the buffer of QIOread. */
#define LONG_LINE 40000

/* Record when a walk pauses innd and whether it resumes it. */
static int walked, paused_at, resumes;

int
ICCpause(const char *reason UNUSED)
{
    paused_at = walked;
    return 0;
}

int
ICCgo(const char *reason UNUSED)
{
    resumes++;
    return 0;
}

static bool
count_cb(void *cookie, const HASH *hash UNUSED, time_t arrived UNUSED,
         time_t posted UNUSED, time_t expires UNUSED,
         const TOKEN *token UNUSED)
{
    (*(int *) cookie)++;
    return true;
}

static bool
keep_cb(void *cookie UNUSED, time_t arrived UNUSED, time_t posted UNUSED,
        time_t expires UNUSED, TOKEN *token UNUSED)
{
    walked++;
    return true;
}

static bool
fail_check(void *cookie UNUSED)
{
    return false;
}

static bool
fail_after_pause(void *cookie UNUSED)
{
    return paused_at == -1;
}

static struct history *
open_history(const char *path, int flags)
{
    struct history *h;

    h = HISopen(path, "hisv6", flags);
    if (h == NULL)
        bail("cannot open %s", path);
    return h;
}

/* The Message-ID of the entry n. */
static const char *
message_id(int n)
{
    static char buffer[64];

    snprintf(buffer, sizeof(buffer), "<%d@hisv6-walk.test>", n);
    return buffer;
}

/* Write a history file with the given lines, and return the number of its
   entries:  "e" is an entry, "m" a short malformed line, "L" an overlong one
   and "U" an overlong one without newline. */
static int
write_history(const char *path, const char *lines)
{
    FILE *f;
    int i, entries = 0;

    HISclose(open_history(path, HIS_CREAT | HIS_RDWR));
    f = fopen(path, "w");
    if (f == NULL)
        sysbail("cannot open %s", path);
    for (; *lines != '\0'; lines++) {
        if (*lines == 'e')
            fprintf(f, "[%s]\t1000000~-~1000000\t@%036d@",
                    HashToText(HashMessageID(message_id(entries++))), 0);
        else
            for (i = 0; i < (*lines == 'm' ? 10 : LONG_LINE); i++)
                putc('x', f);
        if (*lines != 'U')
            putc('\n', f);
    }
    if (fclose(f) == EOF)
        sysbail("cannot write %s", path);
    return entries;
}

static void
remove_history(const char *path)
{
    static const char *const suffixes[] = {"", ".dir", ".index", ".hash",
                                           ".pag"};
    char *file;
    size_t j;

    for (j = 0; j < ARRAY_SIZE(suffixes); j++) {
        file = concat(path, suffixes[j], (char *) 0);
        unlink(file);
        free(file);
    }
}

/* Walk and expire a history file.  Both must succeed if it has an entry, and
   no entry may be missing in the new file. */
static void
test_lines(const char *dir, const char *lines)
{
    struct history *h;
    char *path;
    int i, entries, kept = 0;

    path = concat(dir, "/", lines, (char *) 0);
    entries = write_history(path, lines);

    h = open_history(path, HIS_RDONLY);
    walked = 0;
    paused_at = -1;
    resumes = 0;
    is_bool(entries > 0, HISwalk(h, NULL, &walked, count_cb),
            "%s: status of HISwalk", lines);
    is_int(entries, walked, "%s: entries walked", lines);
    ok(paused_at == -1 && resumes == 0,
       "%s: no server commands without a reason", lines);

    /* A successful walk leaves the server paused for the caller. */
    walked = 0;
    is_bool(entries > 0, HISwalk(h, "test", &walked, count_cb),
            "%s: status of HISwalk with a pause reason", lines);
    is_int(entries, paused_at, "%s: pause only at end of history", lines);
    is_int(entries > 0 ? 0 : 1, resumes, "%s: resume only on failure", lines);

    is_bool(entries > 0, HISexpire(h, NULL, NULL, true, NULL, 0, keep_cb),
            "%s: status of HISexpire", lines);
    HISclose(h);

    h = open_history(path, HIS_RDONLY);
    for (i = 0; i < entries; i++)
        if (HIScheck(h, message_id(i)))
            kept++;
    is_int(entries, kept, "%s: entries in the new history", lines);
    HISclose(h);

    remove_history(path);
    free(path);
}

/* A failed output check should stop a long rewrite before pausing the
   server.  Check again after pausing to cover late arrivals. */
static void
test_checks(const char *dir)
{
    char *path = concatpath(dir, "checked");
    const size_t count = 20000;
    char *lines = xcalloc(count + 1, 1);
    struct history *h;
    int entries;

    memset(lines, 'e', count);
    /* A skipped line at the batch boundary must not defer the check. */
    lines[count / 2 - 1] = 'L';
    entries = write_history(path, lines);
    free(lines);
    h = open_history(path, HIS_RDONLY);
    walked = resumes = 0;
    paused_at = -1;
    ok(!HISexpirechecked(h, NULL, "test", true, NULL, 0, keep_cb, fail_check),
       "a failed output check aborts expiry");
    ok(walked > 0 && walked < entries && paused_at == -1 && resumes == 0,
       "stop partway through the scan without pausing");
    is_string("history expiry output check failed", HISerror(h),
              "the failed check supersedes the skipped line error");
    HISclose(h);

    write_history(path, "e");
    h = open_history(path, HIS_RDONLY);
    walked = resumes = 0;
    paused_at = -1;
    ok(!HISexpirechecked(h, NULL, "test", true, NULL, 0, keep_cb,
                         fail_after_pause),
       "a failed output check after pausing also aborts expiry");
    ok(paused_at == 1 && resumes == 1, "resume once on a late failure");
    is_string("history expiry output check failed", HISerror(h),
              "record the failed check after pausing");
    HISclose(h);
    remove_history(path);
    free(path);
}

int
main(void)
{
    static const char *const files[] = {"eLe",  "eLeLe", "eme", "eU",
                                        "meLe", "Le",    "mL"};
    char tmpdir[] = "hisv6-walk-XXXXXX";
    size_t i;

    plan(8 * ARRAY_SIZE(files) + 6);
    message_handlers_warn(0);

    if (mkdtemp(tmpdir) == NULL)
        sysbail("cannot create temporary directory");
    for (i = 0; i < ARRAY_SIZE(files); i++)
        test_lines(tmpdir, files[i]);
    test_checks(tmpdir);

    if (rmdir(tmpdir) < 0)
        sysdiag("cannot remove %s", tmpdir);
    return 0;
}
