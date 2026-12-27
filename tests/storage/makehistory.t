#! /bin/sh
#
# Test suite for makehistory.

# The count starts at 1 and is updated each time ok is printed.  printcount
# takes "ok" or "not ok".
count=1
printcount() {
    echo "$1 $count $2"
    count=$(expr $count + 1)
}

# Given two files, make sure that the first file exists and that its contents
# match the contents of the second file.
compare() {
    if [ -r "$1" ] && diff "$1" "$2"; then
        printcount "ok"
    else
        printcount "not ok"
    fi
}

make_history() {
    INNCONF="$data/$work/inn.conf" INN_TESTSUITE=1 "$makehistory" -s 10 "$@"
}

# Rebuild a hisv6 database and check the tokens written to its history file.
rebuild() {
    target=$1
    shift
    if make_history "$@" && test -s "$target"; then
        awk '{ print $3 }' "$target" | sort >"$work/tokens"
        compare spool/tokens "$work/tokens"
    else
        printcount "not ok" "rebuild $target"
    fi
}

# Check the error without depending on the system's wording for errno.
check_error() {
    diagnostic=$1
    shift
    status=0
    make_history "$@" 2>"$work/error" || status=$?
    if [ "$status" -eq 1 ] \
        && grep -F "$diagnostic" "$work/error" >/dev/null; then
        printcount "ok" "$diagnostic"
    else
        printcount "not ok" "expected $diagnostic (exit $status)"
        sed 's/^/# /' "$work/error"
    fi
}

# Find the right directory.
sm="../../frontends/sm"
makehistory="../../expire/makehistory"
dirs='../data data tests/data'
for dir in $dirs; do
    if [ -r "$dir/articles/1" ]; then
        cd "$dir" || exit 1
        break
    fi
done
if [ ! -x "$sm" ]; then
    echo "Could not find sm" >&2
    exit 1
fi
if [ ! -x "$makehistory" ]; then
    echo "Could not find makehistory" >&2
    exit 1
fi

# Point sm at the appropriate inn.conf file and create our required directory
# structure.
INNCONF=etc/inn.conf
export INNCONF
mkdir -p spool

# Print out the number of tests
echo 21

# First, store the articles.
$sm -s <articles/1 >spool/tokens
$sm -s <articles/2 >>spool/tokens
$sm -s <articles/3 >>spool/tokens
$sm -s <articles/4 >>spool/tokens
sort <spool/tokens >spool/tokens.new
mv spool/tokens.new spool/tokens

# makehistory changes directory before opening the spool. Give it absolute
# paths to the fixtures and keep the rebuilt history separate from them.
data=$(pwd)
work=$(mktemp -d makehistory.XXXXXXXX) || exit 1
trap 'rm -rf "$work"' 0
mkdir "$work/other" || exit 1
sed -e '/^pathnews:/d' -e '/^patharticles:/d' etc/inn.conf >"$work/inn.conf"
cat >>"$work/inn.conf" <<EOF
pathnews: "$data"
patharticles: "$data/spool"
pathhistory: "$data/$work"
EOF
# A directory in place of the database makes opening it fail even as root.
mkdir "$work/history" || exit 1
check_error "cannot open $data/$work/history"
check_error "can't fopen history $data/$work/other " -f "$data/$work/other"
rmdir "$work/history" || exit 1
check_error "history path '$work/other/' has no filename" -f "$work/other/"
check_error "history path '' has no filename" -f ''
rebuild "$work/history"
rebuild "$work/alternate" -f alternate
rebuild "$work/other/relative" -f "$work/other/relative"
rebuild "$work/other/absolute" -f "$data/$work/other/absolute"

# Run makehistory on the spool to generate only the overview information and
# make sure the correct number of lines were generated.
$makehistory -x -O -S | sort >spool/overview
lines=$(wc -l spool/overview | sed -e 's/^ *//' -e 's/ .*//')
if [ "$lines" = 4 ]; then
    printcount "ok"
else
    printcount "not ok"
fi

# Check the tokens to be sure they're correct.
sed 's/ .*//' spool/overview | sort >spool/tokens-test
compare spool/tokens-test spool/tokens

# Compare the overview data and make sure that it's correct.  We trim off the
# arrival date since we can't really check it, but we leave the expires time.
sed 's/^[^ ]* [^ ]* //' <spool/overview >spool/stripped
compare spool/stripped overview/1-4

run_overview() {
    INNCONF="$data/$work/inn.conf" INN_TESTSUITE=1 "${PERL:-perl}" \
        -e 'alarm 15; exec @ARGV or die "exec $ARGV[0]: $!\n"' "$@"
}

# runtests discards standard error. Show the status and any diagnostics
# as TAP comments on failure. Use the shell's signal numbering for alarm.
report_status() {
    if [ "$2" -gt 128 ]; then
        case $(kill -l "$2" 2>/dev/null) in
        ALRM | SIGALRM)
            echo "# $1 timed out after 15 seconds (status $2)"
            return
            ;;
        esac
    fi
    echo "# $1 returned status $2"
}

# With buffindexed, -F pipes the articles to overchan.  Article 2 is
# crossposted to both groups but is below the low mark in example.test.
# Use a fresh database for each run.  inndf sums over active, so give it
# just one group at a time to check both copies of the crosspost.
check_buffindexed() {
    expected_test="$1 overview records stored"
    expected_config="$2 overview records stored"
    shift 2
    rm -f "$work/group.index"
    dd if=/dev/zero of="$work/buffer" bs=1024 count=1024 2>/dev/null || exit 1
    cat "$work/test" "$work/config" >"$work/active"
    status=0
    run_overview "$makehistory" -x -O -F "$@" 2>"$work/error" || status=$?
    if [ "$status" -eq 0 ]; then
        cp "$work/test" "$work/active"
        test_count=$(run_overview ../../backends/inndf -n 2>>"$work/error")
        test_status=$?
        cp "$work/config" "$work/active"
        config_count=$(run_overview ../../backends/inndf -n 2>>"$work/error")
        config_status=$?
        if [ "$test_status" -eq 0 ] && [ "$config_status" -eq 0 ] \
            && [ "$test_count" = "$expected_test" ] \
            && [ "$config_count" = "$expected_config" ]; then
            printcount "ok" "# buffindexed -F $*"
            return
        fi
        report_status "inndf for example.test" "$test_status"
        report_status "inndf for example.config" "$config_status"
        printf '%s\n' "example.test: $test_count" \
            "example.config: $config_count" \
            | sed 's/^/# /'
    else
        report_status makehistory "$status"
    fi
    sed 's/^/# /' "$work/error"
    printcount "not ok" "# buffindexed -F $*"
}

cp etc/inn-bfx.conf "$work/inn.conf"
cat >>"$work/inn.conf" <<EOF
pathbin: "../../backends"
pathdb: "$work"
pathetc: "$work"
pathrun: "$work"
useoverchan: true
EOF
cp etc/storage.conf "$work/storage.conf"
echo "0:$work/buffer:1024" >"$work/buffindexed.conf"
echo 'example.test 0000000003 0000000003 y' >"$work/test"
echo 'example.config 0000000002 0000000002 y' >"$work/config"
check_buffindexed 3 2
check_buffindexed 1 1 -I

# Drain the pipe before failing so that makehistory must check pclose.
sed "s,^pathbin:.*,pathbin: $work," "$work/inn.conf" >"$work/failed.conf"
mv "$work/failed.conf" "$work/inn.conf"
printf '%s\n' '#! /bin/sh' 'cat >/dev/null' 'exit 1' >"$work/overchan"
chmod +x "$work/overchan"
rm -f "$work/.rebuildoverview"
status=0
run_overview "$makehistory" -x -O -F -I 2>"$work/error" || status=$?
if [ "$status" -eq 1 ] \
    && grep -F 'overchan failed' "$work/error" >/dev/null \
    && [ ! -f "$work/.rebuildoverview" ]; then
    printcount "ok" "# failed overchan"
else
    report_status makehistory "$status"
    sed 's/^/# /' "$work/error"
    printcount "not ok" "# failed overchan"
fi

# makehistory reads storage.conf after closing overview and before forking.
# Hold it there with a FIFO and move the tradindexed directory so that only
# the writer fails to open it.  All four articles fit in the last batch.
sed 's/^ovmethod:.*/ovmethod: tradindexed/' "$work/inn.conf" >"$work/tdx.conf"
mv "$work/tdx.conf" "$work/inn.conf"
echo "pathoverview: $work/overview" >>"$work/inn.conf"
mkdir "$work/overview" || exit 1
cat "$work/test" "$work/config" >"$work/active"
rm -f "$work/.rebuildoverview" "$work/storage.conf"
mkfifo "$work/storage.conf" || exit 1
run_overview sh -c '
    exec >"$1/storage.conf"
    mv "$1/overview" "$1/saved" || exit 1
    cat etc/storage.conf
' sh "$work" 2>"$work/feeder-error" &
feeder=$!
status=0
run_overview "$makehistory" -x -O -F -T "$work" 2>"$work/error" || status=$?
feeder_status=0
wait "$feeder" || feeder_status=$?
if [ "$feeder_status" -eq 0 ] && [ "$status" -eq 1 ] \
    && grep -F 'cannot open overview' "$work/error" >/dev/null \
    && [ ! -f "$work/.rebuildoverview" ]; then
    printcount "ok" "# failed final overview writer"
else
    report_status "FIFO feeder" "$feeder_status"
    report_status makehistory "$status"
    sed 's/^/# /' "$work/feeder-error" "$work/error"
    printcount "not ok" "# failed final overview writer"
fi

# Done with the first test.  Clean up.
rm -rf spool

# Next, store an article with a second Xref header field added after its own
# one, and make sure that the overview information generated by makehistory
# contains the first Xref header field, according to which the article has
# been stored.
mkdir -p spool
xref='Xref: other.example.com example.config:7'
awk -v xref="$xref" '{ print } /^Xref: / { print xref }' articles/1 \
    | $sm -s >spool/tokens
$makehistory -x -O -S | tr '\t' '\n' | grep '^Xref: ' >spool/xref
echo 'Xref: news.example.com example.test:1' >spool/xref-expected
compare spool/xref spool/xref-expected

# Done with the second test.  Clean up.
rm -rf spool

# Store an article with a dot at the beginning of a header field name and of
# two body lines.  The Bytes field counts a CRLF for each native newline, but
# none of the dots added to store the article in wire format.
mkdir -p spool
awk '/^$/ { print ".Dot: value"; print; print ".first"; print ".second"; next }
    { print }' articles/1 >"$work/dots"
$sm -s <"$work/dots" >spool/tokens
$makehistory -x -O -S | cut -f 6 >spool/bytes
echo $(($(wc -c <"$work/dots") + $(wc -l <"$work/dots"))) >spool/bytes-expected
compare spool/bytes spool/bytes-expected
rm -rf spool

# Reach WriteOverLine's group-sorting path without -S.  The first group
# exceeds the old sort-key buffer, but OVadd skips its zero article number.
# Timehash keeps that group name out of spool filenames; tradindexed can
# then store the valid secondary record without hitting a filename limit.
longroot="$data/$work/long"
for part in db etc spool ov-tmp tmp run; do
    mkdir -p "$longroot/$part" || exit 1
done
sed -e '/^pathnews:/d' -e '/^patharticles:/d' \
    -e '/^pathoverview:/d' -e '/^pathtmp:/d' \
    etc/inn-tdx.conf >"$longroot/etc/inn.conf" || exit 1
cat >>"$longroot/etc/inn.conf" <<EOF
pathnews: "$longroot"
patharticles: "$longroot/spool"
pathoverview: "$longroot/ov-tmp"
pathtmp: "$longroot/tmp"
overcachesize: 3
EOF
printf '%s\n' 'method timehash { newsgroups: * class: 0 }' \
    >"$longroot/etc/storage.conf"
echo 'example.test 1 1 y' >"$longroot/db/active"
longgroup=$("${PERL:-perl}" -e 'print "g" x 255') || exit 1
sed "s/^Xref:.*/Xref: host $longgroup:0 example.test:1/" articles/1 \
    >"$longroot/article" || exit 1
INNCONF="$longroot/etc/inn.conf" "$sm" -s <"$longroot/article" \
    >"$longroot/token" || exit 1
status=0
(
    cd "$longroot" || exit 1
    INNCONF="$longroot/etc/inn.conf" INN_TESTSUITE=1 "${PERL:-perl}" \
        -e 'alarm 15; exec @ARGV or die "exec: $!\n"' \
        "$data/$makehistory" -x -O -T tmp
) 2>"$longroot/error" || status=$?
if [ "$status" -eq 0 ] && [ ! -s "$longroot/error" ]; then
    printcount "ok" "# long first Xref group without -S"
else
    report_status "makehistory with a long first Xref group" "$status"
    sed 's/^/# /' "$longroot/error"
    printcount "not ok" "# long first Xref group without -S"
fi
status=0
long_count=$(INNCONF="$longroot/etc/inn.conf" INN_TESTSUITE=1 \
    "${PERL:-perl}" -e 'alarm 15; exec @ARGV or die "exec: $!\n"' \
    ../../backends/inndf -n 2>"$longroot/error") || status=$?
if [ "$status" -eq 0 ] && [ ! -s "$longroot/error" ] \
    && [ "$long_count" = '1 overview records stored' ]; then
    printcount "ok" "# valid secondary Xref group was rebuilt"
else
    report_status "inndf after a long first Xref group" "$status"
    printf '# %s\n' "$long_count"
    sed 's/^/# /' "$longroot/error"
    printcount "not ok" "# valid secondary Xref group was rebuilt"
fi

# Now, we're going to build a tradspool spool containing articles without Xref
# headers except for crossposted messages and then test building overview for
# that, simulating importing an old INN spool.
mkdir -p spool/example/config
mkdir -p spool/example/test
sed '/^Xref:.*/d' articles/1 >spool/example/test/1
sed '/^Xref:.*/d' articles/2 >spool/example/config/1
sed '/^Xref:.*/d' articles/4 >spool/example/test/3
cp articles/3 spool/example/test/2
ln -s ../test/2 spool/example/config/2
# An article number that cannot be represented in a tradspool token must be
# skipped without stopping the scan of the remaining spool.
sed -e '/^Xref:.*/d' -e 's/<example-1@/<example-too-large@/' articles/1 \
    >spool/example/test/4294967297

# Run makehistory on the spool to generate only the overview information and
# make sure the correct number of lines were generated.
touch spool/tradspool.map
$makehistory -x -O -S | sort >spool/overview
lines=$(wc -l spool/overview | sed -e 's/^ *//' -e 's/ .*//')
if [ "$lines" = 4 ]; then
    printcount "ok"
else
    printcount "not ok"
fi

# Compare the overview data and make sure that it's correct.  We trim off the
# arrival date since we can't really check it, but we leave the expires time.
sed -e 's/^[^ ]* [^ ]* //' -e 's/Xref: [^ ]*/Xref:/' spool/overview \
    >spool/stripped
compare spool/stripped overview/1-4stripped

# Done.  Clean up.
rm -rf spool
