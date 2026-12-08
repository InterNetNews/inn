/* Test address template validation and expansion for imapfeed. */

#define LIBTEST_NEW_FORMAT 1

#include "portable/system.h"

#include "../../innfeed/template.h"
#include "tap/basic.h"
#include "tap/string.h"


int
main(void)
{
    char buffer[32];
    size_t length;

    plan(22);

    ok(addressTemplateValid("+%s"), "accept a string conversion");
    ok(addressTemplateValid("%%%s@example.invalid"),
       "accept an escaped percent");
    ok(addressTemplateValid("literal"), "accept a fixed template");
    ok(addressTemplateValid("%.40s"), "accept a numeric precision");
    ok(!addressTemplateValid("%s%s"), "reject multiple conversions");
    ok(!addressTemplateValid("%d"), "reject another conversion");
    ok(!addressTemplateValid("%10s"), "reject a field width");
    ok(!addressTemplateValid("%.*s"), "reject a dynamic precision");
    ok(!addressTemplateValid("%"), "reject a trailing percent");

    length = addressTemplateFormat(buffer, sizeof(buffer), "+%s", "group");
    is_int(6, length, "report the expanded length");
    is_string("+group", buffer, "expand the string conversion");
    length = addressTemplateFormat(buffer, sizeof(buffer), "%%%s", "group");
    is_int(6, length, "count an escaped percent once");
    is_string("%group", buffer, "expand an escaped percent");
    addressTemplateFormat(buffer, sizeof(buffer), "literal", "group");
    is_string("literal", buffer, "expand a fixed template");
    length = addressTemplateFormat(buffer, sizeof(buffer), "%.3s", "group");
    is_int(3, length, "report a precision-limited length");
    is_string("gro", buffer, "apply a numeric precision");

    /* Fill the buffer first so that a misplaced terminator or a write past
       the given size is visible. */
    memset(buffer, 'X', sizeof(buffer));
    length = addressTemplateFormat(buffer, 4, "abcdef%s", "group");
    is_int(11, length, "report the needed length after truncation");
    ok(memcmp(buffer, "abc", 4) == 0, "terminate a truncated expansion");
    ok(buffer[4] == 'X', "leave the bytes past the given size alone");

    /* Truncate inside the substituted value rather than the fixed text. */
    memset(buffer, 'X', sizeof(buffer));
    length = addressTemplateFormat(buffer, 4, "a%s", "group");
    is_int(6, length, "report the needed length for a truncated value");
    ok(memcmp(buffer, "agr", 4) == 0, "terminate a truncated value");
    ok(buffer[4] == 'X', "leave the bytes past a truncated value alone");

    return 0;
}
