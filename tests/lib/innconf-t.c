/* innconf test suite. */

#include "portable/system.h"

#include "inn/innconf.h"
#include "inn/messages.h"
#include "tap/basic.h"
#include "tap/messages.h"

/* We will have strings, integers, bools and lists. */
static const char grep[] =
    "(egrep '^(mta|organization|ovmethod|hismethod|path|port|extraoverview"
    "|pgpverify|docancels)'\
 ../../samples/inn.conf; echo 'domain: \"news.example.org\"';\
 echo 'fromhost: \"news.example.org\"';) > config/tmp";

static const char cat[] =
    "(cat ../../samples/inn.conf | egrep -v '^#(domain|fromhost)';\
 echo 'domain: \"news.example.org\"'; echo 'fromhost: \"news.example.org\"';)\
 > config/tmp2";

int
main(void)
{
    struct innconf *standard;
    FILE *config;

    if (access("../data/config/valid", F_OK) == 0) {
        if (chdir("../data") < 0) {
            sysbail("cannot chdir to ../data");
        }
    } else if (access("data/config/valid", F_OK) == 0) {
        if (chdir("data") < 0) {
            sysbail("cannot chdir to data");
        }
    } else if (access("tests/data/config/valid", F_OK) == 0) {
        if (chdir("tests/data") < 0) {
            sysbail("cannot chdir to tests/data");
        }
    }

    test_init(13);

    if (system(cat) != 0)
        die("Unable to create stripped configuration file");
    if (!innconf_read("config/tmp2"))
        bail("cannot read generated config/tmp2");
    ok(1, true);
    standard = innconf;
    innconf = NULL;
    if (system(grep) != 0)
        die("Unable to create stripped configuration file");
    if (!innconf_read("config/tmp"))
        bail("cannot read generated config/tmp");
    ok(2, true);
    unlink("config/tmp");
    unlink("config/tmp2");
    ok(3, innconf_compare(standard, innconf));
    innconf_free(standard);
    innconf_free(innconf);
    innconf = NULL;
    ok(4, true);

    /* Checking inn.conf. */
    errors_capture();
    if (system(grep) != 0)
        die("Unable to create stripped configuration file");
    ok(5, innconf_check("config/tmp"));
    ok(6, errors == NULL);
    innconf_free(innconf);
    innconf = NULL;
    config = fopen("config/tmp", "a");
    if (config == NULL)
        sysdie("Unable to open stripped configuration file for append");
    fputs("foo: bar\n", config);
    fclose(config);
    ok(7, !innconf_check("config/tmp"));
    unlink("config/tmp");
    ok_string(8, "config/tmp:30: unknown parameter foo\n", errors);
    errors_uncapture();
    free(errors);
    errors = NULL;
    innconf_free(innconf);
    innconf = NULL;
    ok(9, true);

    /* Socket buffer sizes must fit in the int taken by setsockopt. */
    if (system(grep) != 0)
        die("Unable to create stripped configuration file");
    config = fopen("config/tmp", "a");
    if (config == NULL)
        sysdie("Unable to open stripped configuration file for append");
    fprintf(config, "nntprecvbuf: %lu\nnntpsendbuf: 16384\n",
            (unsigned long) INT_MAX + 1);
    fclose(config);
    errors_capture();
    if (!innconf_read("config/tmp"))
        bail("cannot read generated config/tmp");
    ok(10, true);
    ok(11, innconf->nntprecvbuf == 0);
    ok(12, innconf->nntpsendbuf == 16384);
    ok(13, errors != NULL && strstr(errors, "nntprecvbuf exceeds") != NULL);
    errors_uncapture();
    free(errors);
    errors = NULL;
    unlink("config/tmp");
    innconf_free(innconf);
    innconf = NULL;

    return 0;
}
