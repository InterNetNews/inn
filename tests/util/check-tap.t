#! /bin/sh
# Check directive placement and exit status handling in ci/check-tap.

. "${C_TAP_SOURCE:-.}/tap/libtap.sh"
plan 12

checker="${C_TAP_SOURCE:-.}/../ci/check-tap"
work=$(mktemp -d "${TMPDIR:-/tmp}/check-tap-test.XXXXXXXX") \
    || bail "mktemp failed"
trap 'rm -rf "$work"; finish' 0
unset C_TAP_VERBOSE

# Keep the example results out of the enclosing test suite's TAP output.
check_status() {
    expected=$1
    shift
    "$checker" "$@" >"$work/out" 2>"$work/err"
    actual=$?
    if [ "$actual" -ne "$expected" ]; then
        diag "expected status $expected, got $actual"
        sed 's/^/# /' "$work/err"
        return 1
    fi
}

ok "enable verbose output" check_status 0 sh -c 'test "$C_TAP_VERBOSE" = 1'
ok "accept directives before the reason" check_status 0 printf '%s\n' \
    'ok 1 # SKIP not built' 'not ok 2 # todo later' 'ok 3 # description' \
    'ok 4 # skip testing # TODO directives'
ok "reject a directive after a description" check_status 1 \
    echo 'ok 1 - description # skip not built'
line='ok 1 # description # skip not built'
ok "reject a directive after a comment" check_status 1 echo "$line"
ok "copy the command output" grep -Fqx "$line" "$work/out"
ok "identify the offending line" grep -Fqx "$line" "$work/err"
ok "catch a misplaced directive with extra whitespace" check_status 1 \
    echo 'ok  1 - description # ToDo later'
ok "check failing results" check_status 1 echo 'not ok 1 - name # TODO later'
ok "check unnumbered results" check_status 1 echo 'ok - name # skip later'
ok "preserve command failure with a misplaced directive" check_status 42 \
    sh -c 'echo "ok 1 - name # skip later"; exit 42'

# A failed scan must fail the job even if the command succeeded.
printf '%s\n' '#!/bin/sh' 'exit 2' >"$work/awk"
chmod +x "$work/awk" || bail "cannot prepare failing awk"
PATH="$work:$PATH"
ok "report scanner failure" check_status 2 true
ok "preserve command failure when scanning fails" check_status 42 \
    sh -c 'exit 42'
