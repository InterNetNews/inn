/* Check the replication list after growing the Xref buffer. */

#include "portable/system.h"

#include "inn/buffer.h"
#include "inn/innconf.h"
#include "inn/libinn.h"
#include "inn/vector.h"

#define LIBTEST_NEW_FORMAT 1
#include "tap/basic.h"

#include "../../innd/innd.h"

/* Keep the initial allocation live until the pointer has been checked. */
static char initial[32];
static bool moved;

void *xref_test_realloc(void *, size_t, const char *, int);

void *
xref_test_realloc(void *p, size_t size, const char *file, int line)
{
    char *replacement;

    if (p != initial)
        return x_realloc(p, size, file, line);
    replacement = xmalloc(size);
    memcpy(replacement, initial, sizeof(initial));
    moved = true;
    return replacement;
}

int
main(void)
{
    ARTDATA data = {0};
    NEWSGROUP group = {0};
    NEWSGROUP *groups[] = {&group, NULL};
    const char expected[] = "example.test:2";
    char name[] = "example.test";
    char last[16];

    plan(5);
    innconf = xcalloc(1, sizeof(*innconf));
    group.Name = name;
    group.NameLength = strlen(name);
    group.Last = 1;
    group.Lastwidth = 10;
    group.LastString = last;
    GroupPointers = groups;

    Path.data = xstrdup("example.com!");
    Path.used = strlen(Path.data) + 1;
    memcpy(initial, Path.data, Path.used);
    data.Xref = initial;
    data.XrefBufLength = sizeof(initial);

    ok(ARTassignnumbers(&data), "assigned an article number");
    ok(moved, "growing the Xref buffer moved it");
    ok(data.Replic == data.Xref + Path.used, "replication list follows Path");
    is_int(sizeof(expected) - 1, data.ReplicLength, "replication list length");
    ok(memcmp(data.Xref + Path.used, expected, sizeof(expected) - 1) == 0,
       "replication list contains the assigned group and number");

    if (moved)
        free(data.Xref);
    free(Path.data);
    free(innconf);
    return 0;
}
