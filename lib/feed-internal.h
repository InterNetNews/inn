#ifndef INN_FEED_INTERNAL_H
#define INN_FEED_INTERNAL_H

/* Internal to the feed event and TLS implementation. */
#include "feed.h"
#include <event2/event.h>
#ifdef HAVE_FEED_TLS
#    include <openssl/ssl.h>

struct event_base *feed_event_base(void);
const char *feed_tls_error(void);
SSL *feed_tls_session(const char *);
short feed_tls_ready(int, short);
void feed_tls_free(int);
#endif

#endif
