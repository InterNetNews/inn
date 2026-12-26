#include "portable/system.h"

#include "inn/libinn.h"
#include "inn/nntp.h"


/*
**  Send a string of one or more lines down a stdio FILE using RFC 3977
**  conventions.  Return -1 on error.
*/
int
NNTPsendarticle(char *p, FILE *F, bool Terminate)
{
    char *next;
    bool failed;

    for (; p && *p; p = next) {
        /* Temporarily terminate the current line. */
        if ((next = strchr(p, '\n')) != NULL)
            *next++ = '\0';

        /* Restore the newline even if the write fails, so the caller can
         * still spool or retry the complete article. */
        failed = (*p == '.' && putc('.', F) == EOF)
                 || fprintf(F, "%s\r\n", p) == EOF;
        if (next != NULL)
            next[-1] = '\n';
        if (failed)
            return -1;
    }

    if (Terminate && fprintf(F, ".\r\n") == EOF)
        return -1;

    return fflush(F) == EOF || ferror(F) ? -1 : 0;
}
