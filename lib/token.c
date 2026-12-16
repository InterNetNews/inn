/*
**  Convert storage tokens to and from their textual representation.
**
**  Based on the storage API written by Clayton O'Neill in 1997.
*/

#include "portable/system.h"

#include "inn/utility.h"
#include "token.h"

/*
**  History and tombstone files use two uppercase hex digits per byte
**  between '@' delimiters.  Check the whole field before calling the
**  more permissive inn_decode_hex().
*/
bool
inn_decode_token(const char *text, TOKEN *token)
{
    const size_t digits = 2 * sizeof(TOKEN);

    if (text == NULL || text[0] != '@')
        return false;
    if (strspn(text + 1, "0123456789ABCDEF") != digits
        || text[digits + 1] != '@' || text[digits + 2] != '\0')
        return false;
    if (token != NULL)
        inn_decode_hex(text + 1, (unsigned char *) token, sizeof(*token));
    return true;
}


char *
inn_encode_token(const TOKEN *token)
{
    static char text[2 * sizeof(TOKEN) + 3];

    text[0] = '@';
    inn_encode_hex((const unsigned char *) token, sizeof(*token), text + 1,
                   sizeof(text) - 1);
    text[sizeof(text) - 2] = '@';
    text[sizeof(text) - 1] = '\0';
    return text;
}
