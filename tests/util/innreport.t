#! /bin/sh
#
# Test suite for innreport.
#
# Runs innreport from the source tree on a synthetic log file and compares
# its text report with the expected output.  The script is run directly,
# without fixscript, so the test does not depend on an installed INN::Config
# and innconfval; the two INN::Config variables innreport uses are set here.

count=1
printcount() {
    echo "$1 $count $2"
    count=$(expr $count + 1)
}

# runtests preserves its caller's working directory.  Normalize to the test
# build directory so that the relative paths in the test configuration work.
test_root=${C_TAP_BUILD:-}
if [ -z "$test_root" ]; then
    test_root=$(dirname "$0")
    test_root=$(cd "$test_root/.." && pwd)
fi
if ! cd "$test_root"; then
    echo "Bail out! cannot change to test directory $test_root"
    exit 1
fi

scripts="${C_TAP_SOURCE:-.}/../scripts"
innreport="$scripts/innreport.in"
data="data/innreport"
perl=${PERL:-perl}
if [ ! -r "$innreport" ] || [ ! -r "$data/news.notice" ]; then
    echo "Bail out! cannot find innreport or its test data"
    exit 1
fi

# Time::Piece is required by innreport but is absent from some Perl installs.
# Use a separate status so a broken interpreter still fails the test.
"$perl" -e 'exit(eval { require Time::Piece } ? 0 : 77)'
case $? in
0) ;;
77)
    echo "1..0 # skip Time::Piece required for innreport"
    exit 0
    ;;
*)
    echo "Bail out! cannot run $perl"
    exit 1
    ;;
esac

config=$(mktemp "${TMPDIR:-/tmp}/innreport-config.XXXXXXXX") || exit 1
trap 'rm -f "$config"' 0
awk -v scripts="$scripts" \
    '/^ *libpath / { print "    libpath \"" scripts "\";"; next } { print }' \
    "$data/innreport.conf" >"$config" || exit 1

run_innreport() {
    "$perl" -e '
        $INN::Config::version = "INN test suite";
        $INN::Config::pathhttp = ".";
        my $script = shift;
        do $script;
        die $@ if $@;
    ' "$innreport" -f "$config" -notdaily "$1"
}

echo 2

# Run innreport and keep its output, then compare it with the expected one.
output="innreport.output"
if run_innreport "$data/news.notice" >"$output" 2>&1; then
    printcount "ok"
else
    printcount "not ok"
fi
if diff "$data/news.notice.ok" "$output"; then
    printcount "ok"
else
    printcount "not ok"
fi
rm -f "$output"
