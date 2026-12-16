/* Test the storage token format used in history and tombstone files. */

#define LIBTEST_NEW_FORMAT 1

#include "portable/system.h"

#include "inn/storage.h"
#include "tap/basic.h"

int
main(void)
{
    static const TOKEN token = {0x01, 0xab, "\xcd\xef"};
    static const TOKEN empty = {0};
    static const char text[] = "@01ABCDEF0000000000000000000000000000@";
    static const char *const invalid[] = {
        NULL,
        "",
        "@01ABCDEF@",
        "@01ABCDEF000000000000000000000000000000@",
        "@01abcdef0000000000000000000000000000@",
        "@01AB@DEF0000000000000000000000000000@",
        "001ABCDEF0000000000000000000000000000@",
        "@01ABCDEF00000000000000000000000000000",
        "@01ABCDEF0000000000000000000000000000@\n",
    };
    TOKEN parsed;
    size_t i;

    plan(3 + 2 * ARRAY_SIZE(invalid));
    is_string(text, TokenToText(token), "encode token in uppercase hex");
    ok(IsToken(text), "recognize a valid token");
    parsed = TextToToken(text);
    is_blob(&token, &parsed, sizeof(token), "decode all token bytes");

    for (i = 0; i < ARRAY_SIZE(invalid); i++) {
        ok(!IsToken(invalid[i]), "reject invalid token %lu",
           (unsigned long) i);
        parsed = TextToToken(invalid[i]);
        is_blob(&empty, &parsed, sizeof(empty),
                "return a zeroed token for invalid input %lu",
                (unsigned long) i);
    }
    return 0;
}
