/*
**  Files for copies of posts saved by reader tracking.
*/

#include "portable/system.h"

#include "nnrpd.h"

#define TRACKPOST_PREFIX "track."


/*
**  Keep the historical name if it fits in one component on this filesystem.
**  A negative limit means the filesystem did not provide a limit.
*/
char *
TrackPostPath(const char *directory, const char *message_id, long name_max)
{
    const char *name = message_id;
    size_t length = sizeof(TRACKPOST_PREFIX) - 1 + strlen(message_id);

    if (strchr(message_id, '/') != NULL
        || (name_max >= 0 && length > (unsigned long) name_max))
        name = HashToText(HashMessageID(message_id));
    return concat(directory, "/" TRACKPOST_PREFIX, name, (char *) 0);
}


/* Return the attempted pathname for logging, including on failure. */
static FILE *
open_in_directory(const char *directory, const char *message_id, char **path)
{
    long limit = pathconf(directory, _PC_NAME_MAX);
    FILE *file;

    *path = TrackPostPath(directory, message_id, limit);
    file = fopen(*path, "w");
    if (file == NULL && errno == ENAMETOOLONG && limit < 0
        && strchr(message_id, '/') == NULL) {
        /* The filesystem rejected the readable name.  Use the hash. */
        free(*path);
        *path = concat(directory, "/" TRACKPOST_PREFIX,
                       HashToText(HashMessageID(message_id)), (char *) 0);
        file = fopen(*path, "w");
    }
    return file;
}


/*
**  Create the tracking directory on first use and look up its limit again
**  once it exists.
*/
FILE *
TrackPostOpen(char *directory, const char *message_id, char **path)
{
    FILE *file = open_in_directory(directory, message_id, path);

    if (file == NULL && errno == ENOENT && MakeDirectory(directory, false)) {
        free(*path);
        file = open_in_directory(directory, message_id, path);
    }
    return file;
}
