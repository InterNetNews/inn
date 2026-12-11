/*
**  Tests for tracked post file names.
*/

#define LIBTEST_NEW_FORMAT 1

#include "portable/system.h"

#include "inn/libinn.h"
#include "inn/nntp.h"
#include "tap/basic.h"

#include "../../nnrpd/nnrpd.h"


static const char *overridden_directory;
static long overridden_limit;
static bool queried_directory;

long trackpost_pathconf(const char *, int);

/* Exercise limits that differ from what the filesystem reports. */
long
trackpost_pathconf(const char *path, int key)
{
    if (overridden_directory != NULL && key == _PC_NAME_MAX
        && strcmp(path, overridden_directory) == 0) {
        queried_directory = true;
        errno = 0;
        return overridden_limit;
    }
    return pathconf(path, key);
}


static char *
create_post(char *directory, const char *message_id)
{
    char *path;
    FILE *file = TrackPostOpen(directory, message_id, &path);

    if (file == NULL || fclose(file) != 0)
        sysbail("cannot create tracked post %s", path);
    return path;
}


int
main(void)
{
    char maximum[NNTP_MAXLEN_MSGID + 1];
    const char *normal = "<a_b@example>";
    const char *slash = "<a/b@example>";
    char root[] = "trackpost-XXXXXX";
    char *directory, *path, *hashed, *readable, *normal_path, *slash_path;
    FILE *file;
    long limit;
    mode_t mask;
    struct stat status;

    plan(19);
    if (mkdtemp(root) == NULL)
        sysbail("cannot create temporary directory");
    directory = concatpath(root, "trackposts");

    ok(IsValidMessageID(normal, false, false),
       "underscore Message-ID is valid");
    ok(IsValidMessageID(slash, false, false), "slash Message-ID is valid");
    normal_path = TrackPostPath(".", normal, 255);
    slash_path = TrackPostPath(".", slash, 255);
    is_string("./track.<a_b@example>", normal_path,
              "ordinary Message-ID keeps the historical file name");
    ok(strchr(slash_path + 2, '/') == NULL,
       "slash Message-ID does not put a separator in the file name");
    ok(strcmp(normal_path, slash_path) != 0,
       "slash and underscore Message-IDs have distinct file names");
    hashed = concat("./track.", HashToText(HashMessageID(slash)), (char *) 0);
    is_string(hashed, slash_path, "slash Message-ID uses its canonical hash");
    free(slash_path);
    free(normal_path);
    free(hashed);

    memset(maximum, 'a', sizeof(maximum) - 1);
    maximum[0] = '<';
    maximum[NNTP_MAXLEN_MSGID - 3] = '@';
    maximum[NNTP_MAXLEN_MSGID - 2] = 'x';
    maximum[NNTP_MAXLEN_MSGID - 1] = '>';
    maximum[NNTP_MAXLEN_MSGID] = '\0';
    is_int(NNTP_MAXLEN_MSGID, strlen(maximum),
           "maximum Message-ID has the intended length");
    ok(IsValidMessageID(maximum, false, false),
       "maximum-length Message-ID is valid");

    hashed = concat(directory, "/track.", HashToText(HashMessageID(maximum)),
                    (char *) 0);
    readable = concat(directory, "/track.", maximum, (char *) 0);
    path = TrackPostPath(directory, maximum, 255);
    is_string(hashed, path,
              "256-byte component is hashed for a 255-byte limit");
    free(path);
    path = TrackPostPath(directory, maximum, 256);
    is_string(readable, path, "file name exactly at the limit stays readable");
    free(path);
    path = TrackPostPath(directory, maximum, 511);
    is_string(readable, path,
              "256-byte component stays readable for a 511-byte limit");
    free(path);

    mask = umask(0);
    path = create_post(directory, maximum);
    umask(mask);
    ok(access(path, F_OK) == 0,
       "first post creates the directory and tracking file");
    ok(stat(path, &status) == 0 && (status.st_mode & 0777) == ARTFILE_MODE,
       "tracking file uses the configured news file permissions");
    limit = pathconf(directory, _PC_NAME_MAX);
    if (limit < 0)
        skip("filesystem did not report a component limit");
    else
        is_string(limit < 256 ? hashed : readable, path,
                  "stored name follows the tracking filesystem's limit");
    if (unlink(path) != 0)
        sysbail("cannot remove first tracking file");
    free(path);

    overridden_directory = directory;
    overridden_limit = 256;
    if (limit < 0 || limit >= 256) {
        skip("filesystem does not have a lower component limit");
    } else {
        path = create_post(directory, maximum);
        is_string(hashed, path,
                  "ENAMETOOLONG falls back despite the reported limit");
        if (unlink(path) != 0)
            sysbail("cannot remove fallback tracking file");
        free(path);
    }

    queried_directory = false;
    overridden_limit = -1;
    path = create_post(directory, maximum);
    ok(queried_directory, "component limit queried on the tracking directory");
    if (limit < 0)
        skip("filesystem did not report a component limit");
    else
        is_string(limit < 256 ? hashed : readable, path,
                  "unknown limit tries the readable name and hashes if it is "
                  "rejected");
    if (unlink(path) != 0)
        sysbail("cannot remove tracking file");
    free(path);
    path = create_post(directory, normal);
    normal_path = concat(directory, "/track.", normal, (char *) 0);
    is_string(normal_path, path, "unknown limit preserves an ordinary name");
    free(normal_path);
    /* A regular file cannot be used as a tracking directory. */
    overridden_directory = path;
    file = TrackPostOpen(path, normal, &normal_path);
    ok(file == NULL && errno == ENOTDIR,
       "unrelated open errors reach the caller");
    if (file != NULL)
        fclose(file);
    if (unlink(path) != 0 || rmdir(directory) != 0 || rmdir(root) != 0)
        sysbail("cannot clean up tracking directory");
    free(normal_path);
    free(path);
    free(readable);
    free(hashed);
    free(directory);
    return 0;
}
