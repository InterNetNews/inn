/* Certificate and identity policy for implicit TLS transit connections. */

#include "portable/system.h"

#ifdef HAVE_FEED_TLS
#    include "feed-internal.h"
#    include "inn/innconf.h"
#    include "inn/messages.h"
#    include "portable/socket.h"
#    include "tls-key.h"
#    include <openssl/err.h>
#    include <openssl/x509v3.h>

static SSL_CTX *server;
static SSL_CTX *client;

static SSL_CTX *
make_context(bool incoming)
{
    SSL_CTX *ctx;

    ctx = SSL_CTX_new(incoming ? TLS_server_method() : TLS_client_method());
    if (ctx == NULL)
        return NULL;
    if (!SSL_CTX_set_min_proto_version(ctx, TLS1_2_VERSION))
        goto fail;
    SSL_CTX_set_options(ctx, SSL_OP_NO_COMPRESSION);
#    ifdef SSL_OP_NO_RENEGOTIATION
    /* A transit peer never needs renegotiation; refusing it avoids a
       client-driven renegotiation load on the single-threaded server. */
    SSL_CTX_set_options(ctx, SSL_OP_NO_RENEGOTIATION);
#    endif
    if (incoming) {
        /* Transit feeds are long-lived; disabling session caching and
           tickets avoids unbounded cache growth and a static ticket key
           over innd's lifetime. */
        SSL_CTX_set_session_cache_mode(ctx, SSL_SESS_CACHE_OFF);
#    ifdef SSL_OP_NO_TICKET
        SSL_CTX_set_options(ctx, SSL_OP_NO_TICKET);
#    endif
#    ifdef HAVE_SSL_CTX_SET_NUM_TICKETS
        SSL_CTX_set_num_tickets(ctx, 0);
#    endif
        if (!SSL_CTX_use_certificate_chain_file(ctx, innconf->tlscertfile)
            || !SSL_CTX_use_PrivateKey_file(ctx, innconf->tlskeyfile,
                                            SSL_FILETYPE_PEM)
            || !SSL_CTX_check_private_key(ctx))
            goto fail;
    } else {
        SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, NULL);
        if (!SSL_CTX_set_default_verify_paths(ctx))
            goto fail;
        if (innconf->tlscafile != NULL && innconf->tlscafile[0] != '\0'
            && !SSL_CTX_load_verify_locations(ctx, innconf->tlscafile, NULL))
            goto fail;
    }
    return ctx;

fail:
    SSL_CTX_free(ctx);
    return NULL;
}

/* Keep the first cause and discard secondary errors before the next
   operation, including errors left by the crypto provider. */
const char *
feed_tls_error(void)
{
    unsigned long error = ERR_get_error();

    ERR_clear_error();
    return error == 0 ? "TLS setup failed" : ERR_error_string(error, NULL);
}

void
feed_tls_server(void)
{
    SSL_CTX *ctx;

    if (!tls_key_readable(innconf->tlskeyfile))
        die("feed TLS key %s must be a readable regular file with no world "
            "permissions",
            innconf->tlskeyfile);
    ERR_clear_error();
    ctx = make_context(true);

    if (ctx == NULL)
        die("cannot initialize feed TLS: %s", feed_tls_error());
    SSL_CTX_free(server);
    server = ctx;
}

/* Always verify the configured name, regardless of which address won
   the connection attempt.  Numeric addresses do not use SNI. */
SSL *
feed_tls_session(const char *peer)
{
    SSL *ssl;
    struct in_addr ipv4;
#    ifdef HAVE_INET6
    struct in6_addr ipv6;
#    endif
    bool numeric;
    X509_VERIFY_PARAM *param;

    if (peer == NULL)
        return server == NULL ? NULL : SSL_new(server);
    if (peer[0] == '\0' || peer[0] == '.')
        return NULL;
    if (client == NULL)
        client = make_context(false);
    if (client == NULL)
        return NULL;
    ssl = SSL_new(client);
    if (ssl == NULL)
        return NULL;
    param = SSL_get0_param(ssl);
    X509_VERIFY_PARAM_set_hostflags(param,
                                    X509_CHECK_FLAG_NO_PARTIAL_WILDCARDS
                                        | X509_CHECK_FLAG_NEVER_CHECK_SUBJECT);
    numeric = inet_pton(AF_INET, peer, &ipv4) == 1;
#    ifdef HAVE_INET6
    numeric = numeric || inet_pton(AF_INET6, peer, &ipv6) == 1;
#    endif
    if (numeric) {
        if (X509_VERIFY_PARAM_set1_ip_asc(param, peer))
            return ssl;
    } else if (X509_VERIFY_PARAM_set1_host(param, peer, 0)
               && SSL_set_tlsext_host_name(ssl, peer)) {
        return ssl;
    }
    SSL_free(ssl);
    return NULL;
}
#endif
