/*
**  Replacement for a missing setproctitle.
**
**  Provides the same functionality as the BSD function setproctitle on hosts
**  where modifying argv will produce those results.  HP-UX and Fil-C have
**  their own process-title interfaces.  This may be ineffective on some
**  other platforms.
**
**  Before calling setproctitle, it is *required* that setproctitle_init be
**  called, passing it argc and argv as arguments.  setproctitle_init will be
**  stubbed out on those platforms that don't need it.
*/

#include "portable/system.h"

#include "portable/setproctitle.h"

#include "inn/messages.h"

#if HAVE_PSTAT

#    include <sys/param.h>
#    include <sys/pstat.h>

#elif HAVE_ZSETPROCTITLE
#    include <stdfil.h>
#else

#    include "portable/uio.h"

#    include "inn/xmalloc.h"

static struct iovec *title_args;
static int title_argc;
static char *title;
static size_t title_size;

void
setproctitle_init(int argc, char *argv[])
{
    char *end = NULL;
    size_t size;
    int i;

    title_argc = 0;
    title_size = 0;
    if (argc == 0)
        return;
    title_args = xreallocarray(title_args, argc, sizeof(*title_args));

    /* Only adjacent arguments can contribute to one process title.  Save
       each pointer and size before getopt can permute argv or a title
       update can overwrite the original string terminators. */
    for (i = 0; i < argc; i++) {
        if (i > 0 && argv[i] != end)
            break;
        size = strlen(argv[i]) + 1;
        title_args[i].iov_base = argv[i];
        title_args[i].iov_len = size;
        title_size += size;
        title_argc++;
        end = argv[i] + size;
    }
    title = xrealloc(title, title_size);
}

#endif

void
setproctitle(const char *format, ...)
{
    const char *name = message_program_name;
    va_list args;
    int length;
#if HAVE_PSTAT || HAVE_ZSETPROCTITLE
    char title[BUFSIZ];
    const size_t title_size = sizeof(title);
    const char *prefix = "";
#else
    /* A leading dash keeps ps from prepending the program name twice on
       systems that supply it automatically. */
    const char *prefix = "- ";
    size_t used;
    const char *source;
    int i;

    if (title_argc == 0) {
        warn("setproctitle called without setproctitle_init");
        return;
    }
#endif

    length = snprintf(title, title_size, "%s%s%s", prefix, name ? name : "",
                      name ? ": " : "");
    if (length < 0)
        return;
    if ((size_t) length < title_size) {
        va_start(args, format);
        length = vsnprintf(title + length, title_size - length, format, args);
        va_end(args);
        if (length < 0)
            return;
    }

#if HAVE_PSTAT
    {
        union pstun un;

        un.pst_command = title;
        pstat(PSTAT_SETCMD, un, strlen(title), 0, 0);
    }
#elif HAVE_ZSETPROCTITLE
    zsetproctitle(title);
#else
    /* Pad a shorter replacement so ps does not show the old title's tail.
       Even adjacent arguments may be separate objects.  Write each through
       its own pointer, including the last argument's terminating nul. */
    used = strlen(title);
    memset(title + used, ' ', title_size - used - 1);
    title[title_size - 1] = '\0';
    source = title;
    for (i = 0; i < title_argc; i++) {
        memcpy(title_args[i].iov_base, source, title_args[i].iov_len);
        source += title_args[i].iov_len;
    }
#endif
}
