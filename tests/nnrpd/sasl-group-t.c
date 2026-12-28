/* Check selected-group permissions after SASL authentication.  The SASL
   exchange and permission lookup are controlled; group validation is real. */

#define LIBTEST_NEW_FORMAT 1
#include "portable/system.h"
#include "inn/ov.h"
#include "tap/basic.h"

#undef main

#ifdef HAVE_SASL

#    include <sasl/sasl.h>

static int exchange(sasl_conn_t *, const char *, const char *, unsigned int,
                    const char **, unsigned int *);
static int get_property(sasl_conn_t *, int, const void **);
static int new_server(const char *, const char *, const char *, const char *,
                      const char *, const sasl_callback_t *, unsigned int,
                      sasl_conn_t **);
static int set_property(sasl_conn_t *, int, const void *);
static bool clear_overview(OVCTLTYPE, void *);

/* Keep the production authentication state changes and permission check. */
#    define sasl_server_start  exchange
#    define sasl_getprop       get_property
#    define sasl_server_new    new_server
#    define sasl_setprop       set_property
#    define PERMgetaccess      fake_get_access
#    define PERMgetpermissions fake_get_permissions
#    define Reply              fake_reply
#    define ARTclose           fake_close_article
#    define GRPreport          fake_report_group
#    define OVctl              clear_overview
#    include "../../nnrpd/sasl.c"
#    undef OVctl
#    undef GRPreport
#    undef ARTclose
#    undef Reply
#    undef PERMgetpermissions
#    undef PERMgetaccess
#    undef sasl_setprop
#    undef sasl_server_new
#    undef sasl_getprop
#    undef sasl_server_start

static int exchange_result, layer_ssf, reply_code;
static int max_output = NNTP_MAXLEN_COMMAND;
static unsigned int permission_calls;
static bool new_canread;
static char *old_patterns[] = {(char *) "*", NULL};
static char *new_patterns[] = {(char *) "allowed.*", NULL};

static int
exchange(sasl_conn_t *conn UNUSED, const char *mech UNUSED,
         const char *input UNUSED, unsigned int length UNUSED,
         const char **output, unsigned int *outlength)
{
    *output = NULL;
    *outlength = 0;
    return exchange_result;
}

static int
get_property(sasl_conn_t *conn UNUSED, int number, const void **value)
{
    switch (number) {
    case SASL_USERNAME:
        *value = "reader";
        break;
    case SASL_SSF:
        *value = &layer_ssf;
        break;
    case SASL_MAXOUTBUF:
        *value = &max_output;
        break;
    default:
        bail("unexpected SASL property %d", number);
    }
    return SASL_OK;
}

static int
new_server(const char *service UNUSED, const char *host UNUSED,
           const char *realm UNUSED, const char *local UNUSED,
           const char *remote UNUSED, const sasl_callback_t *callbacks UNUSED,
           unsigned int flags UNUSED, sasl_conn_t **conn)
{
    *conn = NULL;
    return SASL_OK;
}

static int
set_property(sasl_conn_t *conn UNUSED, int number UNUSED,
             const void *value UNUSED)
{
    return SASL_OK;
}

void
fake_get_access(bool initial)
{
    if (initial)
        bail("unexpected initial permission lookup");
}

void
fake_get_permissions(void)
{
    permission_calls++;
    PERMreadlist = new_patterns;
    PERMspecified = true;
    PERMcanread = new_canread;
}

void
fake_reply(const char *format UNUSED, ...)
{
    va_list args;

    va_start(args, format);
    reply_code = va_arg(args, int);
    va_end(args);
}

void
fake_close_article(void)
{
}

void
fake_report_group(void)
{
}

static bool
clear_overview(OVCTLTYPE type, void *value UNUSED)
{
    if (type != OVCACHEFREE)
        bail("unexpected overview operation");
    return true;
}

static void
check_login(int ssf, const char *group, bool canread, bool success,
            bool external_layer)
{
    char *args[] = {(char *) "AUTHINFO", (char *) "SASL", (char *) "TEST"};
    bool cleared = success && ssf > 1;
    bool invalid = success && !cleared && group != NULL
                   && (!canread || strcmp(group, "allowed.test") != 0);

    diag("SSF %d, group %s, reading %s, authentication %s, external layer %s",
         ssf, group == NULL ? "none" : group, canread ? "yes" : "no",
         success ? "success" : "failure", external_layer ? "yes" : "no");
    exchange_result = success ? SASL_OK : SASL_BADAUTH;
    layer_ssf = ssf;
    new_canread = canread;
    permission_calls = 0;
    reply_code = 0;
    sasl_ssf = 0;
    encryption_layer_on = external_layer;
    PERMcanauthenticate = true;
    PERMcanauthenticatewithoutSSL = true;
    PERMauthorized = false;
    PERMneedauth = true;
    PERMcanread = true;
    PERMspecified = true;
    PERMreadlist = old_patterns;
    PERMgroupmadeinvalid = false;
    GRPcur = group == NULL ? NULL : xstrdup(group);
    strlcpy(PERMuser, "anonymous", sizeof(PERMuser));

    SASLauth(3, args);
    is_int(success ? NNTP_OK_AUTHINFO : NNTP_FAIL_AUTHINFO_BAD, reply_code,
           "authentication reply");
    is_int(success ? 1 : 0, permission_calls,
           "permissions change only after successful authentication");
    is_int(success, PERMauthorized, "authorization state");
    is_int(invalid, PERMgroupmadeinvalid,
           "selected group follows the new reading permissions");
    is_string(cleared ? NULL : group, GRPcur,
              "only a new encryption layer clears the selected group");
    free(GRPcur);
    GRPcur = NULL;
}

int
main(void)
{
    int ssf;

    plan(60);
    strlcpy(Client.host, "localhost", sizeof(Client.host));
    line_init(&NNTPline);
    for (ssf = 0; ssf <= 1; ssf++) {
        check_login(ssf, "allowed.test", true, true, false);
        check_login(ssf, "denied.test", true, true, false);
        check_login(ssf, "allowed.test", false, true, false);
        check_login(ssf, NULL, true, true, false);
    }
    check_login(2, "allowed.test", true, true, false);
    check_login(2, "denied.test", true, true, false);
    check_login(0, "denied.test", true, false, false);
    check_login(0, "denied.test", true, true, true);
    line_free(&NNTPline);
    return 0;
}

#else

int
main(void)
{
    skip_all("SASL support not configured");
}

#endif
