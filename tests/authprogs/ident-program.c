/* Compile the helper with scripted reads, including on fortified glibc. */
#undef _FORTIFY_SOURCE
#define read ident_test_read
#include "../../authprogs/ident.c"
