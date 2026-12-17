#! /bin/sh
# Test innfeed's checks of the -o option value.

srcdir=${C_TAP_SOURCE:-.}
. "$srcdir/tap/libtap.sh"
plan 8

innfeed=${INNFEED:-${C_TAP_BUILD:-..}/../innfeed/innfeed}
dirs='. innfeed tests/innfeed'
for dir in $dirs; do
    if [ -r "$dir/options.t" ]; then
        cd "$dir" || bail "cannot change to $dir"
        break
    fi
done
test -x "$innfeed" || bail "cannot find innfeed"
INNCONF=${C_TAP_SOURCE:-..}/data/etc/inn.conf
export INNCONF

tmpdir=${TMPDIR:-/tmp}
tmpdir=${tmpdir%/}
work=$(mktemp -d "$tmpdir/innfeed-options.XXXXXXXX") \
    || bail "mktemp failed"
trap 'rm -rf "$work"; finish' 0

# Run innfeed with the given options and -v, which exits after the options
# are processed.  An alarm bounds the run.
run_innfeed() {
    perl -e 'alarm(10); exec(@ARGV) or die "exec: $!\n"' \
        "$innfeed" "$@" -v >"$work/out" 2>"$work/err"
    status=$?
}

# Check that innfeed accepts the given options.
accepted() {
    run_innfeed "$@"
    if [ "$status" -ne 0 ] || ! grep -q 'version' "$work/out"; then
        echo "# status $status" >&2
        sed 's/^/# /' "$work/err" | head -5 >&2
        return 1
    fi
    return 0
}

# Check that innfeed rejects the given -o value as an option error.
rejected() {
    run_innfeed -o "$1"
    if [ "$status" -ne 1 ] \
        || ! grep -q '^Illegal value for -o option$' "$work/err"; then
        echo "# status $status" >&2
        sed 's/^/# /' "$work/err" | head -5 >&2
        return 1
    fi
    return 0
}

ok "-o 1048576 is accepted" accepted -o 1048576
ok "-o 4294967295 is accepted" accepted -o 4294967295
ok "-o given twice is accepted" accepted -o 1 -o 2
ok "-o 0 is rejected" rejected 0
ok "-o -1 is rejected" rejected -1
ok "-o 4294967296 is rejected" rejected 4294967296
ok "-o 12abc is rejected" rejected 12abc
ok "empty -o is rejected" rejected ''
