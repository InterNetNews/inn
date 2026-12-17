/* Test the storage token format used in history and tombstone files. */

#define LIBTEST_NEW_FORMAT 1

#include "portable/system.h"

#include "inn/storage.h"
#include "tap/basic.h"

int
main(void)
{
    static const TOKEN token = {
        0xab,
        0xcd,
        {0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b,
          0x0c, 0x0d, 0x0e, 0x0f, 0x10}
    };
    static const TOKEN empty = {0};
    static const char text[] = "@ABCD0102030405060708090A0B0C0D0E0F10@";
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
