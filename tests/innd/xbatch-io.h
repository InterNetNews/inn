/* File operations used by the XBATCH failure tests. */
#include "portable/system.h"

int xbatch_test_close(int);
int xbatch_test_link(const char *, const char *);
int xbatch_test_rename(const char *, const char *);
time_t xbatch_test_time(time_t *);

#ifdef XBATCH_TEST_IO
#    define close  xbatch_test_close
#    define link   xbatch_test_link
#    define rename xbatch_test_rename
#    define time   xbatch_test_time
#endif
