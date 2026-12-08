/* Tests for locating the virtual host within a counted Path field. */

#define LIBTEST_NEW_FORMAT 1

#include "portable/system.h"

#include "../../nnrpd/nnrpd.h"
#include "tap/basic.h"

int
main(void)
{
    static const char path[] = "relay!vhost.example!origin";
    static const char no_prefix[] = "relay-vhost.example!origin";
    static const char no_suffix[] = "relay!vhost.example-origin";
    static const char inverted[] = "x";
    static const char host[] = "vhost.example!";
    const size_t len = sizeof(host) - 1;
    const char *match = path + strlen("relay!");

    plan(9);
    ok(ARTfindvirtualpath(path, match, host, len) == NULL,
       "host is outside the supplied field");
    ok(ARTfindvirtualpath(path, match + 3, host, len) == NULL,
       "host is only partly inside the field");
    ok(ARTfindvirtualpath(path, match + len, host, len) == NULL,
       "nothing follows the host separator inside the field");
    ok(ARTfindvirtualpath(path, match + len + 1, host, len) == match,
       "one more byte completes the match");
    ok(ARTfindvirtualpath(match, path + sizeof(path) - 1, host, len) == match,
       "host can start the field");
    ok(ARTfindvirtualpath(path, path, host, len) == NULL, "empty field");
    ok(ARTfindvirtualpath(inverted + 1, inverted, host, len) == NULL,
       "inverted field range");
    ok(ARTfindvirtualpath(no_prefix, no_prefix + sizeof(no_prefix) - 1, host,
                          len)
           == NULL,
       "host must follow a Path separator");
    ok(ARTfindvirtualpath(no_suffix, no_suffix + sizeof(no_suffix) - 1, host,
                          len)
           == NULL,
       "host must end at a Path separator");
    return 0;
}
