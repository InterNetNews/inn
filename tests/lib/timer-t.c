/* Check library and application labels in timer summaries. */

#include "portable/system.h"

#include "inn/timer.h"

#define LIBTEST_NEW_FORMAT 1
#include "tap/basic.h"
#include "tap/messages.h"

int
main(void)
{
    static const char *const labels[] = {NULL, "idle"};
    unsigned int i;
    char warning[80];

    plan(4);
    TMRinit(TMR_APPLICATION + ARRAY_SIZE(labels));
    for (i = 0; i < TMR_APPLICATION; i++) {
        TMRstart(i);
        TMRstop(i);
    }
    errors_capture();
    TMRsummary(NULL, labels);
    errors_uncapture();
    ok(errors != NULL && strncmp(errors, "time ", 5) == 0,
       "all library timers have labels");

    /* Leave a gap before the first named application timer. */
    TMRstart(TMR_APPLICATION);
    TMRstop(TMR_APPLICATION);
    TMRstart(TMR_APPLICATION + 1);
    TMRstop(TMR_APPLICATION + 1);
    errors_capture();
    TMRsummary(NULL, labels);
    errors_uncapture();
    snprintf(warning, sizeof(warning), "no label for timer %u\n",
             (unsigned int) TMR_APPLICATION);
    ok(errors != NULL && strstr(errors, warning) != NULL,
       "warning identifies the missing label");
    ok(errors != NULL && strstr(errors, " unknown ") != NULL,
       "the summary uses a fallback label");
    ok(errors != NULL && strstr(errors, " idle ") != NULL,
       "the following label keeps its timer ID");
    free(errors);
    TMRfree();
    return 0;
}
