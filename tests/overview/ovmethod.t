#! /bin/sh
# Overview programs must reject an unset ovmethod without crashing.

srcdir=${C_TAP_SOURCE:-.}
. "$srcdir/tap/libtap.sh"
top=${C_TAP_BUILD:-.}/..
config=$top/include/config.h
test -r "$config" || bail "cannot read $config"

# This configuration disables overview and omits ovmethod.
INNCONF=$srcdir/data/etc/inn.conf
INN_HOSTNAME=news.example.com
export INNCONF INN_HOSTNAME

run_with_timeout() {
    "${PERL:-perl}" -e 'alarm 10; exec @ARGV or die "exec $ARGV[0]: $!\n"' "$@"
}

plan 4
if grep -q '^#define HAVE_BDB ' "$config"; then
    ok_program "ovdb_init rejects an unset ovmethod" 1 \
        "ovdb_init: ovmethod not set to ovdb in inn.conf" \
        run_with_timeout "$top/frontends/ovdb_init" -r

    # Pass SPACES as ovdb_init does.  Both helpers log only to syslog
    # after checking this argument.
    spaces=$(printf '%16s' '')
    for helper in ovdb_monitor ovdb_server; do
        ok_program "$helper rejects an unset ovmethod" 1 "" \
            run_with_timeout "$top/frontends/$helper" "$spaces"
    done
else
    skip_block 3 "Berkeley DB support not compiled"
fi

if grep -q '^#define HAVE_SQLITE3 ' "$config"; then
    ok_program "ovsqlite-server rejects an unset ovmethod" 1 \
        "ovsqlite-server: ovmethod not set to ovsqlite in inn.conf" \
        run_with_timeout "$top/storage/ovsqlite/ovsqlite-server" -d
else
    skip "SQLite support not compiled"
fi
