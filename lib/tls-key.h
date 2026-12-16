#ifndef INN_TLS_KEY_H
#define INN_TLS_KEY_H

#include <sys/stat.h>
#include <unistd.h>

/* Check the target of a symlink, just as OpenSSL will when opening it. */
static inline bool
tls_key_readable(const char *path)
{
    struct stat st;

    return stat(path, &st) == 0 && S_ISREG(st.st_mode)
           && (st.st_mode & 0007) == 0 && access(path, R_OK) == 0;
}

#endif
