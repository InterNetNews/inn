/* Check Xref number parsing by both overview interfaces and cancellation.
   Capture calls to the overview method so that ULONG_MAX does not require
   a large index file.  Retrieve cancellation headers through trash. */

#define LIBTEST_NEW_FORMAT 1

#include "portable/system.h"

#include <limits.h>

#include "inn/innconf.h"
#include "inn/libinn.h"
#include "inn/messages.h"
#include "inn/overview.h"
#include "storage/methods.h"
#include "storage/ovmethods.h"
#include "tap/basic.h"

static unsigned int calls;
static unsigned long seen;
static bool record_matches;
static const char *header;
static const char *payload;

static bool
method_open(int mode UNUSED, int fdlimit UNUSED)
{
    return true;
}

static void
method_close(void)
{
}

static OVADDRESULT
record_add(const char *group, ARTNUM number, TOKEN token UNUSED, char *data,
           int length, time_t arrived UNUSED, time_t expires UNUSED)
{
    char *expected;

    calls++;
    seen = number;
    xasprintf(&expected, "%lu\t%s\r\n", number, payload);
    record_matches = strcmp(group, "example.test") == 0
                     && length == (int) strlen(expected)
                     && memcmp(data, expected, length) == 0;
    free(expected);
    return OVADDCOMPLETED;
}

static bool
record_cancel(const char *group, ARTNUM number)
{
    calls++;
    seen = number;
    record_matches = strcmp(group, "example.test") == 0;
    return true;
}

static ARTHANDLE *
retrieve_header(const TOKEN token, const RETRTYPE amount)
{
    ARTHANDLE *article;

    if (amount != RETR_HEAD)
        bail("unexpected retrieval type");
    article = xcalloc(1, sizeof(*article));
    article->type = token.type;
    article->data = xstrdup(header);
    article->len = strlen(header);
    return article;
}

static void
free_header(ARTHANDLE *article)
{
    free((char *) article->data);
    free(article);
}

static void
check_result(unsigned long expected, const char *operation, const char *number)
{
    ok(calls == (expected == 0 ? 0 : 1)
           && (expected == 0 || (seen == expected && record_matches)),
       "%s parses '%s'", operation, number);
    calls = 0;
    record_matches = false;
}

static void
check_number(const char *number, unsigned long expected,
             unsigned long cancel_expected)
{
    const TOKEN token = {TOKEN_TRASH, 0, ""};
    struct overview *overview;
    struct overview_data article = {0};
    char *xref, *data, *head;

    xasprintf(&xref, "example.test:%s", number);
    /* OVadd parses the last Xref field, then appends CRLF itself. */
    xasprintf(&data, "Subject\tXref: host %s", xref);
    xasprintf(&head, "Xref: host %s\r\n\r\n", xref);
    header = head;
    payload = data;
    if (!OVopen(OV_READ | OV_WRITE))
        bail("cannot open legacy overview interface");
    ok(OVadd(token, data, strlen(data), 1, 0) == OVADDCOMPLETED,
       "OVadd accepts record for '%s'", number);
    check_result(expected, "OVadd", number);
    ok(OVcancel(token), "OVcancel accepts token for '%s'", number);
    check_result(cancel_expected, "OVcancel", number);
    OVclose();

    overview = overview_open(OV_READ | OV_WRITE);
    if (overview == NULL)
        bail("cannot open overview interface");
    article.overview = "Subject";
    payload = article.overview;
    article.overlen = strlen(article.overview);
    article.token = token;
    article.arrived = 1;
    ok(overview_add_xref(overview, xref, &article),
       "overview_add_xref accepts record for '%s'", number);
    check_result(expected, "overview_add_xref", number);
    ok(overview_cancel_xref(overview, token),
       "overview_cancel_xref accepts token for '%s'", number);
    check_result(cancel_expected, "overview_cancel_xref", number);
    overview_close(overview);
    free(head);
    free(data);
    free(xref);
}

int
main(void)
{
    static const struct {
        const char *number;
        unsigned long expected;
        unsigned long cancel_expected;
    } cases[] = {
        {"12",                               12,        12       },
        {"0012",                             12,        12       },
        {"00000000000000000000000000000012", 12,        12       },
        {"0",                                0,         0        },
        {"000",                              0,         0        },
        {"",                                 0,         0        },
        {"+12",                              0,         12       },
        {"-12",                              0,         0        },
        {"x12",                              0,         0        },
        {"12x",                              12,        12       },
        {"12:3",                             12,        12       },
        {"18446744073709551616",             ULONG_MAX, ULONG_MAX},
    };
    FILE *file;
    size_t i;
    char maximum[64];
    char directory[] = "xref-number-tmp.XXXXXX";
    char *config;

    if (mkdtemp(directory) == NULL)
        sysbail("cannot create test directory");
    config = concat(directory, "/storage.conf", (char *) 0);
    file = fopen(config, "w");
    if (file == NULL)
        sysbail("cannot create storage.conf");
    fputs("method trash { newsgroups: * class: 0 }\n", file);
    if (fclose(file) != 0)
        sysbail("cannot write storage.conf");

    innconf = xcalloc(1, sizeof(*innconf));
    innconf->enableoverview = true;
    innconf->ovmethod = xstrdup("xref-test");
    innconf->pathetc = xstrdup(directory);
    ov_methods[0] = (OV_METHOD) {.name = "xref-test",
                                 .open = method_open,
                                 .add = record_add,
                                 .cancel = record_cancel,
                                 .close = method_close};
    for (i = 0; i < NUM_STORAGE_METHODS; i++)
        if (storage_methods[i].type == TOKEN_TRASH) {
            storage_methods[i].retrieve = retrieve_header;
            storage_methods[i].freearticle = free_header;
        }
    if (!SMinit())
        bail("cannot initialize storage: %s", SMerrorstr);

    plan(8 * (ARRAY_SIZE(cases) + 1));
    for (i = 0; i < ARRAY_SIZE(cases); i++)
        check_number(cases[i].number, cases[i].expected,
                     cases[i].cancel_expected);
    snprintf(maximum, sizeof(maximum), "%lu", ULONG_MAX);
    check_number(maximum, ULONG_MAX, ULONG_MAX);

    SMshutdown();
    innconf_free(innconf);
    innconf = NULL;
    if (unlink(config) < 0 || rmdir(directory) < 0)
        sysbail("cannot remove test directory");
    free(config);
    return 0;
}
