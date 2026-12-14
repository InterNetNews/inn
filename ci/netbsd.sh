##  Set up pkgsrc and append the common NetBSD configure options.

export LDFLAGS="-Wl,-rpath,/usr/pkg/lib"

# INN links with -ldb. The pkgsrc db5 package names the library libdb5.
bdb_libdir=$(mktemp -d /tmp/inn-db5.XXXXXX)
ln -s /usr/pkg/lib/libdb5.so "$bdb_libdir/libdb.so"
set -- "$@" --with-canlock=/usr/pkg \
    --with-bdb --with-bdb-include=/usr/pkg/include/db5 \
    --with-bdb-lib="$bdb_libdir" --with-sasl=/usr/pkg --with-perl
