/* File operations used by the XBATCH failure tests. */
#include "portable/system.h"

int xbatch_test_close(int);
int xbatch_test_rename(const char *, const char *);

#ifdef XBATCH_TEST_IO
#    define close  xbatch_test_close
#    define rename xbatch_test_rename
#endif
