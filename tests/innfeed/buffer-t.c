/* Test suite for the innfeed Buffer class. */

#define LIBTEST_NEW_FORMAT 1

#include "portable/system.h"

#include <stdarg.h>

#include "inn/libinn.h"
#include "tap/basic.h"

#include "../../innfeed/buffer.h"

/* Stubs for debugging helpers used by buffer.c. */
void
d_printf(unsigned int level UNUSED, const char *format UNUSED, ...)
{
}

const char *
boolToString(bool value)
{
    return value ? "true" : "false";
}

static void
set_data(Buffer buffer, const char *data)
{
    size_t length = strlen(data);

    memcpy(bufferBase(buffer), data, length);
    bufferSetDataSize(buffer, length);
}

int
main(void)
{
    static const char input[] = ".first\n.second";
    static const char expected[] = "..first\r\n..second\r\n.\r\n";
    static const char newline_input[] = "a\n.b\n";
    static const char newline_expected[] = "a\r\n..b\r\n.\r\n";
    char article[751];
    char borrowed[] = {'a', 'b', '\n', 'X', 'X', 'X', 'X'};
    char original[sizeof(borrowed)];
    Buffer dest, empty;
    Buffer *array, *source_array;
    unsigned int i;
    size_t estimate, size;

    plan(34);

    estimate = 0;
    ok(nntpPrepareBufferEstimate(750, 75, &estimate),
       "estimate NNTP preparation capacity");
    is_int(761, estimate, "include average preparation overhead");

    memset(article, 'a', sizeof(article) - 1);
    article[sizeof(article) - 1] = '\0';
    for (i = 74; i < sizeof(article) - 1; i += 75)
        article[i] = '\n';
    ok(nntpPrepareBufferEstimate(strlen(article), 58, &estimate),
       "estimate capacity using learned preparation overhead");
    is_int(763, estimate, "estimate the prepared article size");
    dest = newBuffer(estimate);
    set_data(dest, article);
    ok(nntpPrepareBuffer(dest), "prepare within the estimated capacity");
    is_int(estimate, bufferSize(dest), "avoid growing the estimated buffer");
    delBuffer(dest);

    estimate = 42;
    ok(!nntpPrepareBufferEstimate(750, 0, &estimate),
       "reject a zero preparation average");
    is_int(42, estimate, "preserve the estimate after a zero average");

    ok(!nntpPrepareBufferEstimate(SIZE_MAX / 2 + 1, 1, &estimate),
       "reject an overflowing preparation estimate");
    is_int(42, estimate, "preserve the estimate after overflow");

    /* An empty buffer is a valid NNTP payload and becomes just ".\r\n". */
    empty = newBuffer(0);
    ok(nntpPrepareBuffer(empty), "prepare an empty payload");
    is_int(3, bufferDataSize(empty), "size the empty payload terminator");
    is_string(".\r\n", bufferBase(empty), "terminate an empty payload");
    delBuffer(empty);

    /* Normal preparation adds CRs, dot-stuffs, and terminates the article. */
    dest = newBuffer(strlen(input));
    set_data(dest, input);
    ok(nntpPrepareBuffer(dest), "prepare an unterminated payload");
    is_int(strlen(expected), bufferDataSize(dest),
           "size a prepared unterminated payload");
    is_string(expected, bufferBase(dest),
              "prepare an unterminated payload correctly");
    delBuffer(dest);

    /* Do not add another blank line when the payload already ends in one. */
    dest = newBuffer(strlen(newline_input));
    set_data(dest, newline_input);
    ok(nntpPrepareBuffer(dest), "prepare a newline-terminated payload");
    is_int(strlen(newline_expected), bufferDataSize(dest),
           "size a prepared newline-terminated payload");
    is_string(newline_expected, bufferBase(dest),
              "prepare a newline-terminated payload correctly");
    delBuffer(dest);

    /* An exact-sized result should reuse the existing buffer capacity. */
    dest = newBuffer(strlen(newline_expected));
    set_data(dest, newline_input);
    size = bufferSize(dest);
    ok(nntpPrepareBuffer(dest), "prepare a payload with exact capacity");
    is_int(size, bufferSize(dest), "keep exact buffer capacity");
    is_string(newline_expected, bufferBase(dest),
              "prepare within existing capacity correctly");
    delBuffer(dest);

    /* Being one byte short should grow to the exact result size. */
    dest = newBuffer(strlen(newline_expected) - 1);
    set_data(dest, newline_input);
    ok(nntpPrepareBuffer(dest), "grow a buffer one byte short");
    is_int(strlen(newline_expected), bufferSize(dest),
           "grow to the exact result size");
    is_string(newline_expected, bufferBase(dest),
              "prepare correctly after one-byte growth");
    delBuffer(dest);

    /* Caller-owned memory has no guaranteed byte for the final null. */
    memcpy(original, borrowed, sizeof(original));
    dest = newBufferByCharP(borrowed, sizeof(borrowed), 3);
    ok(!nntpPrepareBuffer(dest), "reject a caller-owned buffer");
    ok(memcmp(original, borrowed, sizeof(original)) == 0,
       "leave caller-owned memory unchanged");
    delBuffer(dest);

    dest = newBuffer(3);
    set_data(dest, "abc");
    bufferDecrDataSize(dest, 2);
    is_int(1, bufferDataSize(dest), "decrement the data size");
    delBuffer(dest);

    array = dupBufferArray(NULL);
    ok(array != NULL, "duplicate a null buffer array");
    ok(array[0] == NULL, "terminate a duplicated null buffer array");
    free(array);

    dest = newBuffer(4);
    set_data(dest, "ab");
    source_array = makeBufferArray(dest, NULL);
    array = dupBufferArray(source_array);
    free(source_array);
    ok(array != NULL, "duplicate a buffer array");
    ok(array[0] == dest, "preserve the duplicated buffer");
    is_int(2, bufferRefCount(dest),
           "increment the duplicated buffer refcount");
    freeBufferArray(array);
    delBuffer(dest);

    dest = newBuffer(1);
    ok(!expandBuffer(dest, SIZE_MAX), "reject an overflowing expansion");
    delBuffer(dest);

    return 0;
}
