#! /bin/sh
#
# Integration test for ovsqlite direct reader mode.
#
# Starts a real ovsqlite-server, writes test data through it via the
# writer program, kills the server, then verifies the reader program
# can read the WAL-mode database directly without the server.
#
# Written by Kevin Bowling in 2026.

count=1
printcount() {
    echo "$1 $count $2"
    count=$(expr $count + 1)
}

# Report test $1 of the TAP output in $burst_output as the next test, named
# $2: ok, not ok (also when the test is missing), or a skip with its own
# reason, independently of the other tests of that output.  If the program
# that made the output did not exit with status 0 ($burst_rc), no result of
# it counts as ok, even if it printed all of them.
forward_result() {
    if [ "$burst_rc" -ne 0 ]; then
        printcount "not ok" "$2 (writer status $burst_rc)"
        return
    fi
    inner=$(echo "$burst_output" | grep -E "^(not )?ok $1( |\$)" | head -n 1)
    case "$inner" in
    "ok $1 # skip"* | "ok $1 # SKIP"*)
        reason=$(echo "$inner" | sed 's/^ok [0-9]* # [sS][kK][iI][pP] *//')
        printcount "ok" "# skip $reason"
        ;;
    "ok $1" | "ok $1 "*)
        printcount "ok" "$2"
        ;;
    *)
        printcount "not ok" "$2"
        ;;
    esac
}

# runtests preserves its caller's working directory.  Normalize to the test
# build directory so this test works when runtests is called from either the
# repository root or the tests directory.
test_root=${C_TAP_BUILD:-}
if [ -z "$test_root" ]; then
    test_root=$(dirname "$0")
    test_root=$(cd "$test_root/.." && pwd)
fi
if ! cd "$test_root"; then
    echo "Bail out! cannot change to test directory $test_root"
    exit 1
fi

# Find the right directory.
dirs='../data data tests/data'
for dir in $dirs; do
    if [ -r "$dir/overview/basic" ]; then
        testdata="$dir"
        break
    fi
done
if [ -z "$testdata" ]; then
    echo "Could not find test data" >&2
    exit 1
fi

server="../../storage/ovsqlite/ovsqlite-server"
writer="overview/ovsqlite-write.t"
reader="overview/ovsqlite-read.t"
util_source="${C_TAP_SOURCE:-.}/../storage/ovsqlite/ovsqlite-util.in"

# When run from the tests directory, adjust paths.
if [ ! -x "$server" ]; then
    server="../storage/ovsqlite/ovsqlite-server"
fi
if [ ! -x "$writer" ]; then
    writer="./overview/ovsqlite-write.t"
fi
if [ ! -x "$reader" ]; then
    reader="./overview/ovsqlite-read.t"
fi

# Skip if SQLite support was not compiled in.
if ! grep -q '^#define HAVE_SQLITE3' ../include/config.h 2>/dev/null; then
    echo "1..0 # skip SQLite support not compiled"
    exit 0
fi

for prog in "$server" "$writer" "$reader"; do
    if [ ! -x "$prog" ]; then
        echo "1..0 # skip ovsqlite binaries not built"
        exit 0
    fi
done

echo 53

# Set up temp directory with config files.  Use absolute paths because
# the C test programs chdir to the test data directory before reading
# inn.conf.
tmpdir="$(pwd)/ov-tmp-integ"
rm -rf "$tmpdir"
mkdir -p "$tmpdir"

cat >"$tmpdir/inn.conf" <<EOF
domain:          news.example.com
pathhost:        inn.example.com
mta:             "/usr/sbin/sendmail -oi -oem %s"
hismethod:       hisv6
enableoverview:  true
ovmethod:        ovsqlite
wireformat:      true

pathnews:        .
patharchive:     archive
patharticles:    spool
pathoverview:    $tmpdir
pathrun:         $tmpdir
pathetc:         $tmpdir
pathdb:          $tmpdir
pathlog:         $tmpdir
pathtmp:         $tmpdir
EOF

cat >"$tmpdir/ovsqlite.conf" <<EOF
walmode: true
compress: true
cachesize: 1000
readercachesize: 1000
transrowlimit: 10000
transtimelimit: 30.0
EOF

INNCONF="$tmpdir/inn.conf"
export INNCONF

# Stop the server; return 0 if it exited normally or on SIGTERM.  A server
# still running after 30 seconds is killed, which counts as a failure.  The
# watchdog checks every tenth of a second, so it ends soon after the server.
stop_server() {
    kill $server_pid 2>/dev/null
    (
        sw_waited=0
        while kill -0 $server_pid 2>/dev/null; do
            if [ $sw_waited -ge 300 ]; then
                kill -9 $server_pid 2>/dev/null
                break
            fi
            sleep 0.1
            sw_waited=$((sw_waited + 1))
        done
    ) >/dev/null 2>&1 &
    watchdog=$!
    wait $server_pid 2>/dev/null
    server_rc=$?
    kill $watchdog 2>/dev/null
    wait $watchdog 2>/dev/null
    if [ "$server_rc" -ne 0 ] && [ "$server_rc" -ne 143 ]; then
        echo "# ovsqlite-server stopped with status $server_rc"
        return 1
    fi
    return 0
}

# Start the given command with its log in $1/$2. Wait up to $3 seconds
# for a Unix socket or a TCP port file while the child is still running.
# On failure, reap the child and show its diagnostics before returning.
start_server() {
    run_dir=$1
    server_log=$1/$2
    seconds=$3
    shift 3
    rm -f "$run_dir/ovsqlite.sock" "$run_dir/ovsqlite.port"
    "$@" >"$server_log" 2>&1 &
    server_pid=$!
    waited=0
    while kill -0 "$server_pid" 2>/dev/null; do
        if [ -S "$run_dir/ovsqlite.sock" ] \
            || [ -s "$run_dir/ovsqlite.port" ]; then
            return 0
        fi
        if [ "$waited" -ge "$((seconds * 10))" ]; then
            echo "# Timed out waiting $seconds seconds for ovsqlite-server"
            stop_server
            sed 's/^/# /' "$server_log"
            return 1
        fi
        sleep 0.1
        waited=$((waited + 1))
    done
    wait "$server_pid" 2>/dev/null
    echo "# ovsqlite-server exited before opening its listener (status $?)"
    sed 's/^/# /' "$server_log"
    return 1
}

check_stop() {
    if stop_server; then
        printcount "ok" "# $1"
    else
        printcount "not ok" "# $1"
        sed 's/^/# /' "$server_log"
    fi
}

# Fail the startup check and skip only the checks that need this server.
startup_failed() {
    printcount "not ok" "# $1"
    while [ "$count" -le "$2" ]; do
        printcount "ok" "# skip $1 failed"
    done
}

# Test 1: start ovsqlite-server in debug/foreground mode.
if start_server "$tmpdir" server.log 5 "$server" -d; then
    printcount "ok" "# server started"
else
    startup_failed "server startup" 53
    rm -rf "$tmpdir"
    exit 1
fi

# Test 2: a malformed short frame is rejected without an oversized read.
if [ -s "$tmpdir/ovsqlite.port" ]; then
    printcount "ok" "# skip requires a Unix domain socket"
elif perl -MIO::Socket::UNIX -MSocket=SOCK_STREAM -e '
    alarm 10;
    my $socket = IO::Socket::UNIX->new(
        Type => SOCK_STREAM,
        Peer => $ARGV[0],
    ) or exit 1;
    syswrite($socket, pack("L", 3)) == 4 or exit 2;
    my $response = "";
    while (length($response) < 5) {
        sysread($socket, $response, 5 - length($response), length($response))
            or exit 3;
    }
    my ($length, $code) = unpack("LC", $response);
    exit(($length == 5 && $code == 0xc1) ? 0 : 4);
' "$tmpdir/ovsqlite.sock"; then
    printcount "ok" "# malformed short request"
else
    printcount "not ok" "# malformed short request"
    echo "# server log:"
    tail -n 40 "$tmpdir/server.log" | sed 's/^/# /'
fi

# Test 3: a client that pauses after its length prefix does not block another
# client, and the first request completes after its body arrives.
if [ -s "$tmpdir/ovsqlite.port" ]; then
    printcount "ok" "# skip requires a Unix domain socket"
elif perl -MIO::Socket::UNIX -MSocket=SOCK_STREAM -e '
    sub write_all {
        my ($socket, $data) = @_;
        my $offset = 0;
        while ($offset < length($data)) {
            my $written = syswrite(
                $socket, $data, length($data) - $offset, $offset
            );
            defined($written) && $written > 0 or return;
            $offset += $written;
        }
        return 1;
    }

    sub read_response {
        my ($socket) = @_;
        my $response = "";
        while (length($response) < 5) {
            sysread(
                $socket, $response, 5 - length($response), length($response)
            ) or return;
        }
        return unpack("LC", $response);
    }

    sub open_reader {
        my ($path) = @_;
        my $socket = IO::Socket::UNIX->new(Type => SOCK_STREAM, Peer => $path)
            or die "connect: $!";
        # request_hello, protocol version 1, OV_READ.
        write_all($socket, pack("LCLL", 13, 0, 1, 1)) or die "write hello: $!";
        my ($length, $code) = read_response($socket);
        die "expected response_ok" unless defined($length) && $length == 5
            && $code == 0;
        return $socket;
    }

    alarm 10;
    my $first = open_reader($ARGV[0]);
    # A group lookup larger than the initial 1 KiB request buffer.
    my $group = ("test." x 256) . "missing";
    my $body = pack("CS", 3, length($group)) . $group;
    write_all($first, pack("L", 4 + length($body))) or die "write length: $!";

    # Complete an independent handshake before sending the rest of the lookup.
    my $second = open_reader($ARGV[0]);
    write_all($first, $body) or die "write group lookup: $!";
    my ($length, $code) = read_response($first);
    die "expected response_no_group" unless defined($length) && $length == 5
        && $code == 0x84;
' "$tmpdir/ovsqlite.sock"; then
    printcount "ok" "# fragmented request preserves client responsiveness"
else
    printcount "not ok" "# fragmented request preserves client responsiveness"
    echo "# server log:"
    tail -n 40 "$tmpdir/server.log" | sed 's/^/# /'
fi

# Tests 4-7: run the writer (8 TAP tests from inside), including oversized
# records and visibility on an independent connection before the writer closes.
writer_output=$($writer 2>&1)
writer_rc=$?
writer_count=$(echo "$writer_output" | grep -c "^ok ")
if [ $writer_rc -eq 0 ] && [ "$writer_count" -eq 8 ]; then
    printcount "ok" "# writer open"
    printcount "ok" "# writer load and oversized record handling"
    if echo "$writer_output" | grep -qi '^ok 7.*# *skip'; then
        printcount "ok" "# skip SQLite did not enable WAL mode"
    else
        printcount "ok" "# idle commit visible while writer remains open"
    fi
    printcount "ok" "# writer close"
else
    echo "# Writer failed (rc=$writer_rc):"
    echo "$writer_output" | sed 's/^/# /'
    printcount "not ok" "# writer open"
    printcount "not ok" "# writer load"
    printcount "not ok" "# idle commit visible while writer remains open"
    printcount "not ok" "# writer close"
fi

# Test 8: stop the server gracefully.
check_stop "server stopped"

# Tests 9-18: report database statistics and vacuum with ovsqlite-util.
# Run the source directly with -p so the test does not depend on an installed
# INN::Config and innconfval.  The server is already stopped, so vacuum can
# take an exclusive lock offline.
if [ ! -r "$util_source" ] \
    || ! "${PERL:-perl}" -MDBI -MDBD::SQLite -MCompress::Zlib -e 1 \
        >/dev/null 2>&1; then
    printcount "ok" "# skip ovsqlite-util dependencies unavailable"
    printcount "ok" "# skip ovsqlite-util dependencies unavailable"
    printcount "ok" "# skip ovsqlite-util dependencies unavailable"
    printcount "ok" "# skip ovsqlite-util dependencies unavailable"
    printcount "ok" "# skip ovsqlite-util dependencies unavailable"
    printcount "ok" "# skip ovsqlite-util dependencies unavailable"
    printcount "ok" "# skip ovsqlite-util dependencies unavailable"
    printcount "ok" "# skip ovsqlite-util dependencies unavailable"
    printcount "ok" "# skip ovsqlite-util dependencies unavailable"
    printcount "ok" "# skip ovsqlite-util dependencies unavailable"
else
    stats_output=$("${PERL:-perl}" "$util_source" -s -p "$tmpdir" 2>&1)
    stats_rc=$?
    if [ $stats_rc -eq 0 ]; then
        printcount "ok" "# statistics command"
    else
        echo "# ovsqlite-util -s failed (rc=$stats_rc):"
        echo "$stats_output" | sed 's/^/# /'
        printcount "not ok" "# statistics command"
    fi
    if echo "$stats_output" | grep -q '^Schema version: 1$'; then
        printcount "ok" "# schema version statistic"
    else
        printcount "not ok" "# schema version statistic"
    fi
    if echo "$stats_output" | grep -q '^Journal mode: wal$'; then
        printcount "ok" "# journal mode statistic"
    else
        printcount "not ok" "# journal mode statistic"
    fi
    compression=disabled
    if grep -q '^#define HAVE_ZLIB 1$' ../include/config.h; then
        compression=enabled
    fi
    if echo "$stats_output" | grep -Fxq "Compression: $compression"; then
        printcount "ok" "# compression statistic"
    else
        printcount "not ok" "# compression statistic"
    fi
    if echo "$stats_output" | grep -q '^Page count: [1-9][0-9]*$'; then
        printcount "ok" "# page count statistic"
    else
        printcount "not ok" "# page count statistic"
    fi
    # Eleven groups from overview/basic and the empty size test group.
    if echo "$stats_output" | grep -q '^Total groups: 12$' \
        && echo "$stats_output" | grep -q '^Active groups: 12$' \
        && echo "$stats_output" | grep -q '^Deleted groups: 0$'; then
        printcount "ok" "# group count statistics"
    else
        echo "# unexpected -s group counts:"
        echo "$stats_output" | sed 's/^/# /'
        printcount "not ok" "# group count statistics"
    fi
    if echo "$stats_output" | grep -q '^Total articles: 99$' \
        && echo "$stats_output" \
        | grep -q '^Articles in active groups: 99$' \
        && echo "$stats_output" \
        | grep -q '^Articles in deleted groups: 0$' \
        && echo "$stats_output" | grep -q '^Orphan articles: 0$'; then
        printcount "ok" "# article count statistics"
    else
        echo "# unexpected -s article counts:"
        echo "$stats_output" | sed 's/^/# /'
        printcount "not ok" "# article count statistics"
    fi
    if echo "$stats_output" | grep -q '^WAL file size: [0-9][0-9]* bytes$'; then
        printcount "ok" "# WAL file size statistic"
    else
        printcount "not ok" "# WAL file size statistic"
    fi

    vac_output=$("${PERL:-perl}" "$util_source" -v -p "$tmpdir" 2>&1)
    vac_rc=$?
    if [ $vac_rc -eq 0 ] \
        && echo "$vac_output" | grep -q '^Vacuum complete\.$'; then
        printcount "ok" "# vacuum command"
    else
        echo "# ovsqlite-util -v failed (rc=$vac_rc):"
        echo "$vac_output" | sed 's/^/# /'
        printcount "not ok" "# vacuum command"
    fi

    stats_after=$("${PERL:-perl}" "$util_source" -s -p "$tmpdir" 2>&1)
    if echo "$stats_after" | grep -q '^Total articles: 99$' \
        && echo "$stats_after" | grep -q '^Total groups: 12$'; then
        printcount "ok" "# counts after vacuum"
    else
        echo "# unexpected counts after vacuum:"
        echo "$stats_after" | sed 's/^/# /'
        printcount "not ok" "# counts after vacuum"
    fi
fi

# Tests 19-23: run the reader (5 TAP tests from inside).
reader_output=$($reader 2>&1)
reader_rc=$?
reader_count=$(echo "$reader_output" | grep -c "^ok ")
if [ $reader_rc -eq 0 ] && [ "$reader_count" -eq 5 ]; then
    printcount "ok" "# reader open (direct)"
    printcount "ok" "# group stats"
    printcount "ok" "# article data"
    printcount "ok" "# search order"
    printcount "ok" "# reopen"
else
    echo "# Reader failed (rc=$reader_rc):"
    echo "$reader_output" | sed 's/^/# /'
    printcount "not ok" "# reader open (direct)"
    printcount "not ok" "# group stats"
    printcount "not ok" "# article data"
    printcount "not ok" "# search order"
    printcount "not ok" "# reopen"
fi

# Tests 24-26: server restart resilience.
# Simulate INN restart: start a new server against the existing WAL database,
# shut it down, verify the reader can still read all data.  This is the
# scenario where nnrpd outlives a server restart cycle.
if start_server "$tmpdir" server2.log 5 "$server" -d; then
    printcount "ok" "# server restart"
    check_stop "server re-stop"

    # Check the data again after the restart.
    reader_output=$($reader 2>&1)
    reader_rc=$?
    reader_count=$(echo "$reader_output" | grep -c "^ok ")
    if [ $reader_rc -eq 0 ] && [ "$reader_count" -eq 5 ]; then
        printcount "ok" "# reader after restart"
    else
        echo "# Reader after restart failed (rc=$reader_rc):"
        echo "$reader_output" | sed 's/^/# /'
        printcount "not ok" "# reader after restart"
    fi
else
    startup_failed "server restart" 26
fi

# Tests 27-42: the idle commit, a burst of writes, cutoff and rejections.
# Start a server once more and let the writer add a burst of articles to
# one group, one article every 100 milliseconds, while an independent SQL
# connection checks that nothing is committed during the burst and that the
# commit follows once the writes stop, even with read requests arriving.
# A record of the maximum size that does not compress is then read back
# through the server and, once it is stopped, by the direct reader.
# This is done last because the burst changes the database.
if start_server "$tmpdir" server3.log 5 "$server" -d; then
    printcount "ok" "# server start for the burst"
    burst_output=$($writer burst 2>&1)
    burst_rc=$?
    if [ $burst_rc -ne 0 ]; then
        echo "# Burst writer failed (rc=$burst_rc):"
        echo "$burst_output" | sed 's/^/# /'
    fi
    forward_result 1 "# burst writer open"
    forward_result 2 "# no commit during a burst of writes"
    forward_result 3 "# idle commit not postponed by read requests"
    forward_result 4 "# crosspost with below-cutoff group first"
    forward_result 5 "# lowest stored article before enabling the cutoff"
    forward_result 6 "# oversized records below and at the original low mark"
    forward_result 7 "# crosspost with below-cutoff group last"
    forward_result 8 "# oversized records skipped by the client"
    forward_result 9 "# fitting group missing on the server"
    forward_result 10 "# fitting record below the cutoff on the server"
    forward_result 11 "# fitting record stored on the server"
    forward_result 12 "# full-size record read back through the server"
    forward_result 13 "# burst writer close"
    check_stop "server stop after the burst"
    burst_output=$($writer fullsize 2>&1)
    burst_rc=$?
    if [ $burst_rc -ne 0 ]; then
        echo "# Direct read of the full-size record failed (rc=$burst_rc):"
        echo "$burst_output" | sed 's/^/# /'
    fi
    forward_result 1 "# full-size record read back by the direct reader"
else
    startup_failed "server start for the burst" 42
fi

# Tests 43-53: the WAL probe.  A directory in place of the shared-memory
# file of the probe's scratch database, ovsqlite.db-probe-<pid>, makes WAL
# mode unusable there, as on a filesystem where that file cannot be mapped.
# The server must then warn, keep a new database in rollback mode, and still
# store and serve data; once WAL mode works, it must switch the database to
# it.  Keep the directory name no longer than ov-tmp-integ so that the
# socket path stays within the limit of a deep build path.
fbdir="$(pwd)/ov-tmp-fb"
rm -rf "$fbdir"
mkdir -p "$fbdir"
cat >"$fbdir/inn.conf" <<EOF
domain:          news.example.com
pathhost:        inn.example.com
mta:             "/usr/sbin/sendmail -oi -oem %s"
hismethod:       hisv6
enableoverview:  true
ovmethod:        ovsqlite
wireformat:      true

pathnews:        .
patharchive:     archive
patharticles:    spool
pathoverview:    $fbdir
pathrun:         $fbdir
pathetc:         $fbdir
pathdb:          $fbdir
pathlog:         $fbdir
pathtmp:         $fbdir
EOF
cp "$tmpdir/ovsqlite.conf" "$fbdir/ovsqlite.conf"
INNCONF="$fbdir/inn.conf"
export INNCONF

# Start a server against $fbdir with log file $1; return 0 once it listens.
# With $2 "block", a directory stands in place of the shared-memory file of
# the server's probe; with "stale", a file stands in place of its scratch
# database, which a probe that runs removes.  Wait up to 30 seconds: a new
# database can take several seconds on a slow system.
start_fallback_server() {
    # The shell replaces itself with the server, so $$ is the server's pid.
    start_server "$fbdir" "$1" 30 sh -c 'if [ "$3" = stale ]; then
            : >"$1/ovsqlite.db-probe-$$"
        else
            mkdir -p "$1/ovsqlite.db-probe-$$-shm"
        fi && exec "$2" -d' sh "$fbdir" "$server" "$2"
}

# Run the reader through the server; return 0 if all its tests passed.
fallback_reader() {
    reader_output=$($reader 2>&1)
    reader_rc=$?
    reader_count=$(echo "$reader_output" | grep -c "^ok ")
    if [ $reader_rc -eq 0 ] && [ "$reader_count" -eq 5 ]; then
        return 0
    fi
    echo "# Reader failed (rc=$reader_rc):"
    echo "$reader_output" | sed 's/^/# /'
    return 1
}

# Print bytes 18 and 19 of the header of database $1 as two decimal numbers:
# "1 1" in rollback mode, "2 2" in WAL mode.  od pads differently between
# systems ("1 1 ", "001 001"), so normalize its output.
header_bytes() {
    hb_bytes=$(od -An -tu1 -j18 -N2 "$1" 2>/dev/null)
    read -r hb_first hb_second hb_rest <<EOF
$hb_bytes
EOF
    if [ -n "$hb_second" ] && [ -z "$hb_rest" ]; then
        echo "$(expr "$hb_first" + 0) $(expr "$hb_second" + 0)"
    fi
}

if start_fallback_server server.log block; then
    printcount "ok" "# server start with an unusable WAL probe"
    if grep -q 'cannot use WAL mode' "$fbdir/server.log"; then
        printcount "ok" "# probe failure reported"
    else
        sed 's/^/# /' "$fbdir/server.log"
        printcount "not ok" "# probe failure reported"
    fi
    # The writer must see a database not in WAL mode, which its test 7 gives
    # as the reason for its skip.
    writer_output=$($writer 2>&1)
    writer_rc=$?
    writer_count=$(echo "$writer_output" | grep -c "^ok ")
    if [ $writer_rc -eq 0 ] && [ "$writer_count" -eq 8 ] \
        && echo "$writer_output" \
        | grep -q '^ok 7 # skip SQLite did not enable WAL mode'; then
        printcount "ok" "# writer works in rollback mode"
    else
        echo "# Writer failed (rc=$writer_rc):"
        echo "$writer_output" | sed 's/^/# /'
        printcount "not ok" "# writer works in rollback mode"
    fi
    if fallback_reader; then
        printcount "ok" "# data read back through the server"
    else
        printcount "not ok" "# data read back through the server"
    fi
    # A successful journal deletion at shutdown must not be reported as
    # a failure.
    if stop_server \
        && ! grep -q 'failed to delete the rollback journal' \
            "$fbdir/server.log"; then
        printcount "ok" "# server stopped in rollback mode"
    else
        sed 's/^/# /' "$fbdir/server.log"
        printcount "not ok" "# server stopped in rollback mode"
    fi
else
    startup_failed "server start with an unusable WAL probe" 53
    rm -rf "$tmpdir" "$fbdir"
    exit 1
fi

header=$(header_bytes "$fbdir/ovsqlite.db")
if [ "$header" = "1 1" ]; then
    printcount "ok" "# database not switched to WAL mode"
else
    printcount "not ok" "# database not switched to WAL mode (header: $header)"
fi

# Print the files of a probe's scratch database left in directory $1,
# leaving out the directories the tests put in place of shared-memory files.
probe_leftovers() {
    for pl_file in "$1"/ovsqlite.db-probe-*; do
        if [ -e "$pl_file" ] && [ ! -d "$pl_file" ]; then
            echo "$pl_file"
        fi
    done
}

# The data must survive a restart, which runs the failing probe again on
# the existing database, and the database must stay out of WAL mode.
if start_fallback_server server2.log block; then
    restart_ok=true
    fallback_reader || restart_ok=false
    stop_server || restart_ok=false
    header=$(header_bytes "$fbdir/ovsqlite.db")
    if [ "$restart_ok" = true ] && [ "$header" = "1 1" ]; then
        printcount "ok" "# data kept after a restart, still not in WAL mode"
    else
        sed 's/^/# /' "$fbdir/server2.log"
        printcount "not ok" "# data kept after a restart (header: $header)"
    fi

    leftovers=$(probe_leftovers "$fbdir")
    if [ -z "$leftovers" ] \
        && grep -q 'cannot use WAL mode' "$fbdir/server2.log"; then
        printcount "ok" "# scratch database removed after a failed probe"
    else
        echo "# Scratch files left after the failed probe: $leftovers"
        printcount "not ok" "# scratch database removed after a failed probe"
    fi
else
    startup_failed "server restart in rollback mode" 50
fi

# Once WAL mode works, a probe runs again on the database, which is still in
# rollback mode: it must remove a stale scratch database of its process
# first and its own afterwards, and the server must then switch the database
# to WAL mode.  Expire groups with this last server, as that purges most of
# the test data.
if start_fallback_server server3.log stale; then
    wal_ok=true
    burst_output=$($writer expire 2>&1)
    burst_rc=$?
    if [ $burst_rc -ne 0 ]; then
        echo "# Expire writer failed (rc=$burst_rc):"
        echo "$burst_output" | sed 's/^/# /'
    fi
    stop_server || wal_ok=false
    header=$(header_bytes "$fbdir/ovsqlite.db")
    leftovers=$(probe_leftovers "$fbdir")
    if [ "$wal_ok" = true ] \
        && [ "$header" = "2 2" ] && [ -z "$leftovers" ]; then
        printcount "ok" "# scratch database removed after a working probe"
    else
        sed 's/^/# /' "$fbdir/server3.log"
        echo "# Database header: $header, scratch files: $leftovers"
        printcount "not ok" "# scratch database removed after a working probe"
    fi
    forward_result 1 "# group not processed by an expiration run purged"
    forward_result 2 "# group created during an expiration run kept"
else
    startup_failed "server start with a working WAL probe" 53
fi
INNCONF="$tmpdir/inn.conf"
export INNCONF

# Clean up.
rm -rf "$tmpdir" "$fbdir"
