/* Test the storage token format used in history and tombstone files. */

#define LIBTEST_NEW_FORMAT 1

#include "portable/system.h"

#include "inn/innconf.h"
#include "inn/storage.h"
#include "tap/basic.h"

#include "../../storage/cnfs/cnfs-private.h"

/* CNFS is the first method in the dispatch table.  A type with no
   method must not fall through to it, even when CNFS is configured. */
static void
check_unknown_type(void)
{
    struct innconf config = {.pathetc = (char *) "."};
    char dir[] = "token-XXXXXX";
    TOKEN cnfs = {.type = 3}, unknown = {.type = 7};
    bool writable = true;
    char *text;
    FILE *file;

    if (CNFS_HDR_PAGESIZE % getpagesize() != 0) {
        skip_block(6, "CNFS does not support this page size");
        return;
    }
    if (mkdtemp(dir) == NULL || chdir(dir) < 0)
        sysbail("cannot create test directory");
    file = fopen("storage.conf", "w");
    if (file == NULL
        || fputs("method cnfs { newsgroups: * class: 0 options: TEST }\n",
                 file)
               == EOF
        || fclose(file) != 0)
        sysbail("cannot write storage.conf");
    file = fopen("cycbuff.conf", "w");
    if (file == NULL
        || fputs("cycbuff:BUF:buf:1024\nmetacycbuff:TEST:BUF\n", file) == EOF
        || fclose(file) != 0)
        sysbail("cannot write cycbuff.conf");
    file = fopen("buf", "w");
    if (file == NULL || ftruncate(fileno(file), 1024 * 1024) < 0
        || fclose(file) != 0)
        sysbail("cannot create CNFS buffer");
    innconf = &config;
    if (!SMsetup(SM_RDWR, &writable) || !SMinit())
        bail("cannot initialize CNFS");
    ok(SMprobe(SELFEXPIRE, &cnfs, NULL), "CNFS articles self-expire");
    ok(!SMprobe(SELFEXPIRE, &unknown, NULL), "unknown type is not CNFS");
    ok(SMretrieve(unknown, RETR_STAT) == NULL && SMerrno == SMERR_UNINIT,
       "spool check reports an unknown method as unconfigured");
    ok(!SMcancel(unknown) && SMerrno == SMERR_UNINIT,
       "cancellation reports an unknown method as unconfigured");
    file = tmpfile();
    if (file == NULL)
        sysbail("cannot open removal list");
    ok(!SMprintfiles(file, unknown, NULL, 0) && ftell(file) == 0,
       "do not schedule an unknown token for removal");
    fclose(file);
    text = SMexplaintoken(unknown);
    ok(strstr(text, "cnfs") == NULL, "do not decode an unknown type as CNFS");
    free(text);
    SMshutdown();
    innconf = NULL;
    if (unlink("buf") < 0 || unlink("cycbuff.conf") < 0
        || unlink("storage.conf") < 0 || chdir("..") < 0 || rmdir(dir) < 0)
        sysbail("cannot remove test directory");
}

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

    plan(3 + 2 * ARRAY_SIZE(invalid) + 6);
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
    check_unknown_type();
    return 0;
}
