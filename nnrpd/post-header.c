/*
**  Storage for article header fields not present in the standard table.
*/

#include "portable/system.h"

#include "inn/xmalloc.h"
#include "post.h"

#define HEADER_DELTA 20

char **OtherHeaders;
size_t OtherCount;
size_t OtherSize;

void
OtherHeaderEnsureCapacity(size_t count)
{
    if (OtherSize < 2 || count >= OtherSize - 1) {
        do {
            OtherSize += HEADER_DELTA;
        } while (count >= OtherSize - 1);
        OtherHeaders = xrealloc(OtherHeaders, OtherSize * sizeof(char *));
    }
}
