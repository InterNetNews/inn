/*
 * concat test suite.
 *
 * The canonical version of this file *used to be* maintained in the
 * rra-c-util package, which can be found at
 * <https://www.eyrie.org/~eagle/software/rra-c-util/>.
 *
 * Written by Russ Allbery <eagle@eyrie.org>
 *
 * The authors hereby relinquish any claim to any copyright that they may have
 * in this work, whether granted under contract or by operation of law or
 * international treaty, and hereby commit to the public, at large, that they
 * shall not, at any time in the future, seek to enforce any copyright in this
 * work against any person or entity, or prevent any person or entity from
 * copying, publishing, distributing or creating derivative works of this
 * work.
 */

#define LIBTEST_NEW_FORMAT 1

#include <stdlib.h>

#include "inn/libinn.h"
#include "tap/basic.h"

#define END (char *) 0

static void
check_string(const char *expected, char *result, const char *description)
{
    is_string(expected, result, "%s", description);
    free(result);
}

int
main(void)
{
    plan(13);

    /* clang-format off */
    check_string("a",     concat("a",                   END), "concat 1");
    check_string("ab",    concat("a", "b",              END), "concat 2");
    check_string("ab",    concat("ab", "",              END), "concat 3");
    check_string("ab",    concat("", "ab",              END), "concat 4");
    check_string("",      concat("",                    END), "concat 5");
    check_string("abcde", concat("ab", "c", "", "de",   END), "concat 6");
    check_string("abcde", concat("abc", "de", END, "f", END), "concat 7");

    check_string("/foo",             concatpath("/bar", "/foo"),        "path 1");
    check_string("/foo/bar",         concatpath("/foo", "bar"),         "path 2");
    check_string("./bar",            concatpath("/foo", "./bar"),       "path 3");
    check_string("/bar/baz/foo/bar", concatpath("/bar/baz", "foo/bar"), "path 4");
    check_string("./foo",            concatpath(NULL, "foo"),           "path 5");
    check_string("/foo/bar",         concatpath(NULL, "/foo/bar"),      "path 6");
    /* clang-format on */

    return 0;
}
