/* Test the argv-based setproctitle replacement. */

#define LIBTEST_NEW_FORMAT 1

#include "portable/system.h"
#include "portable/setproctitle.h"

#include "inn/messages.h"
#include "tap/basic.h"

int
main(void)
{
#if HAVE_SETPROCTITLE || HAVE_PSTAT || HAVE_ZSETPROCTITLE
    skip_all("this platform uses a system process-title interface");
#else
    char packed[] = "nnrpd\0-s\0.............";
    char *args[] = {packed, packed + 6, packed + 9, NULL};
    char gap[] = "reader\0!unrelated";
    char *split[] = {gap, gap + 8, NULL};
    char tiny[] = "";
    char *empty[] = {tiny, NULL};

    plan(7);
    message_program_name = "nnrpd";
    setproctitle_init(3, args);
    /* getopt may rearrange the pointers after initialization. */
    args[1] = args[2];
    args[2] = packed + 6;
    setproctitle("%s %s", "host", "ARTICLE");
    is_string("- nnrpd: host ARTICLE ", packed, "use the -s padding");
    setproctitle("x");
    is_string("- nnrpd: x            ", packed, "clear a longer title");
    setproctitle("123456789012345");
    is_string("- nnrpd: 1234567890123", packed, "truncate at the last byte");

    message_program_name = NULL;
    setproctitle_init(2, split);
    setproctitle("read");
    is_string("- read", gap, "title fits exactly in the first argument");
    setproctitle("reading");
    is_string("- read", gap, "truncate at a gap between arguments");
    is_string("!unrelated", gap + 7, "preserve the gap and later argument");

    setproctitle_init(1, empty);
    setproctitle("reading");
    is_string("", tiny, "keep an empty argument terminated");
#endif
    return 0;
}
