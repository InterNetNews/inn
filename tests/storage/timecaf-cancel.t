#! /bin/sh
# Check the status and tombstones of queued timecaf cancellations.

. "${C_TAP_SOURCE:-.}/tap/libtap.sh"
plan 7
root=$(cd "${C_TAP_BUILD:-.}/.." && pwd) || bail "cannot find build tree"
work=$(mktemp -d "${TMPDIR:-/tmp}/timecaf-cancel.XXXXXXXX") \
    || bail "mktemp failed"
work=$(cd "$work" && pwd) || bail "cannot find work directory"
trap 'rm -rf "$work"; finish' 0
cd "$work" || bail "cannot enter work directory"
mkdir etc spool db || bail "mkdir failed"
export INNCONF="$work/etc/inn.conf" INN_TESTSUITE=1
cat >"$INNCONF" <<END
domain: example.invalid
mta: "/bin/false"
hismethod: hisv6
enableoverview: false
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
