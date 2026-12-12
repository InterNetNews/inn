/* Test archive path construction across buffer growth. */

#include "portable/system.h"

#include "inn/buffer.h"
#include "inn/concat.h"
#include "inn/xmalloc.h"
#include "tap/basic.h"

extern struct buffer *archive_test_build_path(const char *, const char *,
                                              const char *);

static char *old_data;

void archive_test_append(struct buffer *, const char *, size_t);

/* Keep the original allocation live while appending the group name so that
   the result cannot depend on whether realloc grows a block in place. */
void
archive_test_append(struct buffer *path, const char *data, size_t length)
{
    size_t used = path->used + path->left;

    if (old_data == NULL && used != 0 && used + length > path->size) {
        old_data = path->data;
        path->data = xmalloc(path->size);
        memcpy(path->data, old_data, used);
    }
    buffer_append(path, data, length);
}

int
main(void)
{
    const size_t root_length = 1012;
    char *expected;
    char *root;
    struct buffer *path;

    test_init(2);

    root = xmalloc(root_length + 1);
    memset(root, 'a', root_length);
    root[root_length] = '\0';

    path = archive_test_build_path(root, "example.test", "123");
    ok(1, old_data != NULL);

    expected = concat(root, "/example/test/123", (char *) 0);
    ok_string(2, expected, path->data);

    free(old_data);
    free(expected);
    free(root);
    buffer_free(path);
    return 0;
}
