/* Internal storage token conversions shared by history and storage. */

#ifndef INN_TOKEN_H
#define INN_TOKEN_H

#include "inn/storage.h"

BEGIN_DECLS

/* Validate text and, if token is non-NULL, store the result on success. */
bool inn_decode_token(const char *text, TOKEN *token);

/* Return the token in a static buffer overwritten by the next call. */
char *inn_encode_token(const TOKEN *token);

END_DECLS

#endif /* INN_TOKEN_H */
