/* Test capacity tracking for non-standard article headers. */

#include "portable/system.h"

#include "../../nnrpd/post.h"
#include "tap/basic.h"

int
main(void)
{
    size_t i;
    size_t initial_size;
    size_t grown_size;
    char **grown_headers;

    test_init(6);

    /* An article containing only standard headers starts with no extras. */
    OtherHeaderEnsureCapacity(OtherCount);
    initial_size = OtherSize;
    ok(1, initial_size > 1);

    /* Perl may then add enough extra headers to exhaust that allocation. */
    for (i = 0; i <= initial_size; i++) {
        OtherHeaderEnsureCapacity(i);
        OtherHeaders[i] = (char *) "value";
    }
    ok(2, OtherSize > initial_size);
    ok(3, OtherHeaders[initial_size] != NULL);

    /* The real capacity remains available even though OtherCount is zero. */
    grown_headers = OtherHeaders;
    OtherHeaderEnsureCapacity(OtherCount);
    ok(4, OtherSize > initial_size && OtherHeaders == grown_headers);

    /* A later article with only a few extra headers, kept by the filter, must
       not shrink the allocation either:  POST still relies on the capacity
       reached before, and a following article may use all of it again. */
    grown_size = OtherSize;
    for (i = 0; i < 3; i++) {
        OtherHeaderEnsureCapacity(i);
        OtherHeaders[i] = (char *) "value";
    }
    ok(5, OtherSize == grown_size && OtherHeaders == grown_headers);
    for (i = 0; i + 1 < grown_size; i++) {
        OtherHeaderEnsureCapacity(i);
        OtherHeaders[i] = (char *) "value";
    }
    ok(6, OtherSize == grown_size && OtherHeaders == grown_headers);

    free(OtherHeaders);
    return 0;
}
