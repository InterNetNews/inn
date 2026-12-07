/* Exercise getlist's active filter with a list supplied on standard input. */

#define main getlist_main
int getlist_main(int, char **);
#include "../../frontends/getlist.c"
#undef main

/* Stop immediately if the filter warns again about the same input. */
__attribute__((__format__(printf, 2, 0))) static void
warn_once(size_t length, const char *format, va_list args, int error)
{
    static bool seen;

    if (seen)
        die("unexpected second warning");
    seen = true;
    message_log_stderr(length, format, args, error);
}

int
main(void)
{
    struct nntp *nntp;

    alarm(10);
    message_program_name = "getlist";
    message_handlers_warn(1, warn_once);
    nntp = nntp_new(STDIN_FILENO, -1, 128 * 1024, 5);
    print_active(nntp, "y");
    nntp_free(nntp);
    message_handlers_reset();
    return 0;
}
