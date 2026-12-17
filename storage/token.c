/*
**  Convert storage tokens to and from text.
**
**  Based on the storage API written by Clayton O'Neill in 1997.
*/

#include "portable/system.h"

#include "inn/storage.h"
#include "inn/utility.h"

/*
**  History and tombstone files use two uppercase hex digits per byte
**  between '@' delimiters.  Check the whole field before calling the
**  more permissive inn_decode_hex().
*/
bool
IsToken(const char *text)
{
    const size_t digits = 2 * sizeof(TOKEN);

    if (text == NULL || text[0] != '@')
        return false;
    return strspn(text + 1, "0123456789ABCDEF") == digits
           && text[digits + 1] == '@' && text[digits + 2] == '\0';
}


/*
**  Return the token in a static buffer overwritten by the next call.
*/
char *
TokenToText(const TOKEN token)
{
    static char text[2 * sizeof(TOKEN) + 3];

    text[0] = '@';
    inn_encode_hex((const unsigned char *) &token, sizeof(token), text + 1,
                   sizeof(text) - 1);
    text[sizeof(text) - 2] = '@';
    text[sizeof(text) - 1] = '\0';
    return text;
}


/*
**  Decode a storage token.  Return a zeroed token for invalid input.
*/
TOKEN
TextToToken(const char *text)
{
    TOKEN token;

    if (IsToken(text))
        inn_decode_hex(text + 1, (unsigned char *) &token, sizeof(token));
    else
        memset(&token, 0, sizeof(token));
    return token;
}
