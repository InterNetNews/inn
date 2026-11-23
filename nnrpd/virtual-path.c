/*
**  Find the configured virtual host within a Path field body.
*/

#include "portable/system.h"

#include "nnrpd.h"

/* end points just past the field body.  virtual_path includes its final
   '!', which must be followed by at least one more byte in the field. */
const char *
ARTfindvirtualpath(const char *path, const char *end, const char *virtual_path,
                   size_t virtual_len)
{
    const char *p;
    char previous = '\0';

    if (end < path || virtual_len == 0)
        return NULL;
    for (p = path; (size_t) (end - p) > virtual_len; previous = *p++) {
        if ((previous == '\0' || previous == '!') && *p == *virtual_path
            && strncasecmp(p, virtual_path, virtual_len - 1) == 0
            && (p[virtual_len - 1] == '!' || p[virtual_len - 1] == '\0'))
            return p;
    }
    return NULL;
}
