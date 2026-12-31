#! /bin/sh
# Check the status and tombstones of queued timecaf cancellations.

. "${C_TAP_SOURCE:-.}/tap/libtap.sh"
plan 16
root=$(cd "${C_TAP_BUILD:-.}/.." && pwd) || bail "cannot find build tree"
data=$(cd "${C_TAP_SOURCE:-.}/data" && pwd) || bail "cannot find test data"
work=$(mktemp -d "${TMPDIR:-/tmp}/timecaf-cancel.XXXXXXXX") \
    || bail "mktemp failed"
work=$(cd "$work" && pwd) || bail "cannot find work directory"
trap 'rm -rf "$work"; finish' 0
cd "$work" || bail "cannot enter work directory"
mkdir etc spool db ov-tmp || bail "mkdir failed"
export INNCONF="$work/etc/inn.conf" INN_TESTSUITE=1
cat >"$INNCONF" <<END
domain: example.invalid
mta: "/bin/false"
hismethod: hisv6
enableoverview: true
ovmethod: tradindexed
useoverchan: true
pathoverview: "$work/ov-tmp"
runasuser: "$(id -un)"
runasgroup: "$(id -gn)"
pathnews: "$work"
patharticles: "$work/spool"
groupbaseexpiry: true
END
echo 'method timecaf { newsgroups: * class: 0 }' >etc/storage.conf
sm="$root/frontends/sm"
bad=spool/timecaf-00/00/0000.CF
blocked=@040000000000000100000000000000000000@
other=@040000000001000100000000000000000000@
mkdir -p "$bad" || bail "cannot block CAF file"

# Without tombstones the last flush still has to affect the exit status.
"$sm" -r "$blocked" >out 2>err
ok "sm -r reports a failed final flush" test "$?" -eq 1
ok "the warning names the file" grep -Fq '0000.CF' err

# The next token is already gone, so its cancellation succeeds.
echo 'expiretombstone: true' >>"$INNCONF"
printf '%s\n' "$blocked" "$other" | "$sm" -qd >out 2>err
ok "sm -d remembers an earlier failure on standard input" test "$?" -eq 1
ok "sm -q suppresses cancellation warnings" test ! -s err
ok_program "only the successful cancellation is logged" \
    0 "$other" cat db/cancels.tombstone
rmdir "$bad" || bail "cannot unblock CAF file"
ok "sm -r retries the failed cancellation" "$sm" -r "$blocked"
ok "the retry is logged" grep -Fxq "$blocked" db/cancels.tombstone

# Move the CAF to time zero so that expireover caches the table
# of contents.  The helper blocks writes after reading the table.
helper="$root/tests/expire/delayrm-test"
"$sm" -s <"$data/articles/1" >token || bail "cannot store article"
blocked=$(sed 's/^@0400......../@040000000000/' token)
mv spool/timecaf-00/*/*.CF "$bad" || bail "cannot move CAF file"
echo 'example.test 1 1 y' >db/active
echo '*:A:0:0:0' >etc/expire.ctl
"$root/storage/tradindexed/tdx-util" -c -n example.test \
    || bail "cannot create overview group"
sed -n "/Xref: .* example[.]test:1/s/^/$blocked 1120456320 /p" \
    "$data/overview/1-4" >input
"$root/backends/overchan" input || bail "cannot add overview record"
ok_program "the article has overview" 0 present \
    "$helper" lookup example.test 1
INN_TEST_DELAYRM="$blocked" "$helper" -s -q >out 2>err
ok "expireover reports a failed cancellation" test "$?" -eq 1
ok "the warning names the blocked file" grep -Fq '0000.CF' err
ok_program "keep overview for retry" 0 present "$helper" lookup example.test 1
ok "no false tombstone is published" test ! -e db/expireover.tombstone
rmdir "$bad" && mv saved.CF "$bad" || bail "cannot restore CAF file"
"$sm" "$blocked" >retry.out 2>err
ok "the article is still available" test "$?" -eq 0
ok "retry expiration" "$root/expire/expireover" -s -q
ok_program "retry expires overview" 0 absent "$helper" lookup example.test 1
ok "retry publishes the tombstone" grep -Fxq "$blocked" db/expireover.tombstone
