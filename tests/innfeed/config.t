#! /bin/sh
# Check quoted string ownership in the innfeed configuration parser.

srcdir=${C_TAP_SOURCE:-.}
. "$srcdir/tap/libtap.sh"
plan 12

innfeed=${INNFEED:-${C_TAP_BUILD:-.}/../innfeed/innfeed}
test -x "$innfeed" || bail "cannot find innfeed"
tmpdir=${TMPDIR:-/tmp}
tmpdir=${tmpdir%/}
work=$(mktemp -d "$tmpdir/innfeed-config.XXXXXXXX") \
    || bail "mktemp failed"
trap 'rm -rf "$work"; finish' 0
mkdir -p "$work/etc" "$work/spool/articles" "$work/spool/innfeed" \
    "$work/run" "$work/log" "$work/db" || bail "mkdir failed"

INNCONF="$work/etc/inn.conf"
export INNCONF
cat >"$INNCONF" <<EOF
domain: example.org
mta: "/usr/sbin/sendmail %s"
hismethod: hisv6
enableoverview: false
pathnews: "$work"
EOF
cat >"$work/etc/storage.conf" <<EOF
method trash {
    newsgroups: *
    class: 0
}
EOF

# Bound the parser run so that an EOF handling regression cannot hang CI.
run_config() {
    printf '%s' "$1" >"$work/etc/innfeed.conf"
    perl -e 'alarm(10); exec(@ARGV) or die "exec: $!\n"' \
        "$innfeed" -C -c "$work/etc/innfeed.conf" \
        </dev/null >"$work/out" 2>"$work/err"
    status=$?
}

accepted() {
    run_config "$2"
    if [ "$status" -ne 0 ]; then
        sed 's/^/# /' "$work/err"
    fi
    ok "$1 is accepted" test "$status" -eq 0
}

rejected() {
    run_config "$2"
    if [ "$status" -ne 1 ] \
        || ! grep -q '^config file error:.*syntax error' "$work/err"; then
        sed 's/^/# /' "$work/err"
    fi
    ok "$1 exits with status 1" test "$status" -eq 1
    ok "$1 reports a syntax error" \
        grep -q '^config file error:.*syntax error' "$work/err"
}

prefix='peer feed {
    ip-name: '
suffix='
}
'
accepted 'unquoted value' "$prefix"'127.0.0.1'"$suffix"
accepted 'quoted value' "$prefix"'"127.0.0.1"'"$suffix"
rejected 'unterminated string' "$prefix"'"127.0.0.1'
rejected 'unterminated string with newline' "$prefix"'"127.0.0.1
'
rejected 'unterminated empty string' "$prefix"'"'
rejected 'unterminated escape' "$prefix\"127.0.0.1\\"
rejected 'unterminated second string' "$prefix"'"127.0.0.1"
    password: "unfinished'
