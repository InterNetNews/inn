/*
**  Domain authenticator.
**
**  Compares the domain of the client connection to the first argument given
**  on the command line, and returns the host portion of the connecting host
**  as the user if it matches.
*/

#include "portable/system.h"

#include "inn/libinn.h"
#include "inn/messages.h"
#include "libinnauth.h"

int
main(int argc, char *argv[])
{
    char *p, *host;
    struct res_info *res;

    if (argc != 2)
        die("Usage: domain <domain>");
    message_program_name = "domain";

    /* Read the connection information from stdin. */
    res = get_res_info(stdin);
    if (res == NULL)
        die("did not get ClientHost data from nnrpd");
    host = res->clienthostname;

    /* Check the host against the provided domain.  Allow the domain to be
       specified both with and without a leading period; if without, make sure
       that there is a period right before where it matches in the host. */
    p = strstr(host, argv[1]);
    if (p == host) {
        warn("host %s matches the domain exactly", host);
        free_res_info(res);
        return 1;
    }
    if (p == NULL || (argv[1][0] != '.' && p != host && *(p - 1) != '.')) {
        warn("host %s didn't match domain %s", host, argv[1]);
        free_res_info(res);
        return 1;
    }

    /* Peel off the portion of the host before where the provided domain
       matches and return it as the user. */
    if (argv[1][0] != '.')
        p--;
    *p = '\0';
    print_user(host);
    free_res_info(res);
    return 0;
}
