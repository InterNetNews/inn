#! /bin/sh
# Test tdx-util with an incomplete active file.

srcdir=${C_TAP_SOURCE:-.}
. "$srcdir/tap/libtap.sh"
plan 13

tdxutil=${C_TAP_BUILD:-.}/../storage/tradindexed/tdx-util
test -x "$tdxutil" || bail "cannot find tdx-util"
work=$(mktemp -d "${TMPDIR:-/tmp}/tdx-util.XXXXXXXX") || bail "mktemp failed"
trap 'rm -rf "$work"; finish' 0
INNCONF="$work/inn.conf"
INN_TESTSUITE=true
export INNCONF INN_TESTSUITE
sed '/^pathoverview:/d' "$srcdir/data/etc/inn-tdx.conf" >"$INNCONF" \
    || bail "cannot copy inn.conf"
echo "pathdb: \"$work\"" >>"$INNCONF"
echo "pathoverview: \"$work\"" >>"$INNCONF"

run_tdx() {
    "${PERL:-perl}" -e 'alarm 15; exec @ARGV or die "exec $ARGV[0]: $!\n"' \
        "$tdxutil" "$@"
}

# Use distinct high water marks to identify the groups in any dump order.
for n in 1 2 3 4; do
    run_tdx -c -n "example.$n" -a "$n" || bail "cannot create example.$n"
done
{
    echo 'example.1 0000000001 0000000002 y'
    echo 'example.2 0000000002 0000000003'
    "${PERL:-perl}" -e 'print "example.3 ", "x" x 65536, "\n"'
    echo 'example.4 0000000004 0000000005 y'
} >"$work/active"

run_tdx -i >"$work/dump" 2>"$work/errors"
ok "dump the index despite errors in active" test "$?" -eq 0
ok "identify the malformed line" \
    grep -Fq 'malformed active file line 2' "$work/errors"
ok "identify the overlong line" \
    grep -Fq 'overlong active file line 3' "$work/errors"
ok "keep the first group name" grep -q '^example\.1 1 ' "$work/dump"
ok "use a hash for the malformed line" \
    grep -Eq '^[[:xdigit:]]{32} 2 ' "$work/dump"
ok "use a hash for the overlong line" \
    grep -Eq '^[[:xdigit:]]{32} 3 ' "$work/dump"
ok "read names after the damage" grep -q '^example\.4 4 ' "$work/dump"

# Neither audit can use a partial group list.
cp "$work/group.index" "$work/before" || bail "cannot save group index"
for mode in -A -F; do
    ok_program "$mode reports an aborted audit" 1 \
        'tdx-util: tradindexed: malformed active file line 2
tdx-util: tradindexed: cannot hash active file' run_tdx "$mode"
done
ok "leave every group in the index" cmp "$work/before" "$work/group.index"

# A completed audit can report a problem and still succeed.
cat >"$work/active" <<'EOF'
example.1 0000000001 0000000002 m
example.2 0000000002 0000000003 y
example.3 0000000003 0000000004 y
example.4 0000000004 0000000005 y
EOF
for mode in -A -F; do
    ok_program "$mode completes with a flag mismatch" 0 \
        'tdx-util: tradindexed: flag for example.1 differs from the active file' \
        run_tdx "$mode"
done
ok_program "audit succeeds after repair" 0 '' run_tdx -A
