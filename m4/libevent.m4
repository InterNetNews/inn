dnl Optional libevent backend for feed connections.  Keep it opt-in even
dnl when both libraries are installed.  Link libevent_core: OpenBSD keeps
dnl libevent 1.4 as libevent.so in base and ships only the split libevent 2
dnl libraries.
AC_DEFUN([INN_LIB_LIBEVENT_OPTIONAL],
[INN_LIB_HELPER_VAR_INIT([LIBEVENT])
 INN_LIB_HELPER_WITH_OPTIONAL([libevent], [libevent], [LIBEVENT])
 AS_IF([test x"$inn_use_LIBEVENT" = xtrue], [
    INN_LIB_HELPER_PATHS([LIBEVENT])
    INN_LIB_HELPER_SWITCH([LIBEVENT])
    AC_CHECK_HEADER([event2/event.h], [],
        [AC_MSG_ERROR([libevent 2 headers required for --with-libevent])])
    AC_CHECK_LIB([event_core], [event_base_new_with_config],
        [LIBEVENT_LIBS="-levent_core"
         AC_DEFINE([HAVE_LIBEVENT], [1], [Use libevent for feed I/O.])],
        [AC_MSG_ERROR([libevent 2 required for --with-libevent])])
    AS_IF([test x"$inn_use_OPENSSL" = xtrue], [
        INN_LIB_OPENSSL_SWITCH
        LIBS="-levent_openssl -levent_core $LIBS $CRYPTO_LIBS"
        AC_LINK_IFELSE([AC_LANG_PROGRAM([[
#include <event2/bufferevent.h>
#include <event2/bufferevent_ssl.h>
#include <event2/bufferevent_struct.h>
#include <event2/event.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>
        ]], [[
            SSL_CTX *ctx = SSL_CTX_new(TLS_client_method());
            SSL *ssl = SSL_new(ctx);
            struct bufferevent *bev;
            SSL_CTX_set_min_proto_version(ctx, TLS1_2_VERSION);
            X509_VERIFY_PARAM_set_hostflags(SSL_CTX_get0_param(ctx),
                                           X509_CHECK_FLAG_NEVER_CHECK_SUBJECT);
            bev = bufferevent_openssl_socket_new(NULL, -1, ssl,
                                                 BUFFEREVENT_SSL_CONNECTING, 0);
            event_active(&bev->ev_read, EV_READ, 1);
        ]])], [
            LIBEVENT_LIBS="-levent_openssl -levent_core $OPENSSL_LIBS $CRYPTO_LIBS"
            LIBEVENT_LDFLAGS="$OPENSSL_LDFLAGS $LIBEVENT_LDFLAGS"
            AC_DEFINE([HAVE_FEED_TLS], [1], [Support implicit TLS for feeds.])
            AC_CHECK_FUNCS([SSL_CTX_set_num_tickets SSL_has_pending])
        ], [AC_MSG_ERROR([need libevent OpenSSL support and modern TLS APIs])])
        INN_LIB_OPENSSL_RESTORE
    ])
    INN_LIB_HELPER_RESTORE([LIBEVENT])
 ])])
