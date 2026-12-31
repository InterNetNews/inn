#! /bin/sh
# A failed queued timecaf cancellation must leave the list for retry.

. "${C_TAP_SOURCE:-.}/tap/libtap.sh"
plan 16
root=$(cd "${C_TAP_BUILD:-.}/.." && pwd) || bail "cannot find build tree"
src=$(cd "${C_TAP_SOURCE:-.}/.." && pwd) || bail "cannot find sources"
work=$(mktemp -d "${TMPDIR:-/tmp}/fastrm-timecaf.XXXXXXXX") \
    || bail "mktemp failed"
work=$(cd "$work" && pwd) || bail "cannot find work directory"
trap 'rm -rf "$work"; finish' 0
cd "$work" || bail "cannot enter work directory"
mkdir bin etc spool db log || bail "mkdir failed"
export INNCONF="$work/etc/inn.conf" SPOOL="$work/spool" PATHDB="$work/db"
export MOST_LOGS="$work/log" MAILCMD="$work/bin/mail" NEWSMASTER=test.invalid
export PATH="$root/expire:$PATH"
cat >"$INNCONF" <<END
domain: example.invalid
mta: "/bin/false"
hismethod: hisv6
enableoverview: false
pathnews: "$work"
patharticles: "$SPOOL"
END
echo 'method timecaf { newsgroups: * class: 0 }' >etc/storage.conf
printf '%s\n' '#! /bin/sh' 'cat >"$MOST_LOGS/mail"' >bin/mail
chmod +x bin/mail || bail "chmod failed"

# Use a directory to make the CAF open fail even when running as root.
bad=spool/timecaf-00/00/0000.CF
for when in last switch; do
    mkdir -p "$bad" || bail "cannot block CAF file"
    echo '@040000000000000100000000000000000000@' >remove.list
    if [ "$when" = switch ]; then
        # A second, successful switch must not clear the first failure.
        echo '@040000000001000100000000000000000000@' >>remove.list
        echo '@040000000002000100000000000000000000@' >>remove.list
    fi
    cp remove.list expected
    cp remove.list db/expireover.tombstone.NEW
    /bin/sh "$src/expire/expirerm.in" remove.list >out 2>err
    ok "$when: expirerm reports failure" test "$?" -eq 1
    ok "$when: identify the CAF file" grep -Fq '0000.CF' err
    ok "$when: retain the entire removal list" cmp -s expected remove.list
    ok "$when: leave tombstones pending" \
        cmp -s expected db/expireover.tombstone.NEW
    ok "$when: notify the administrator" test -s log/mail

    # Retrying a token whose CAF file is already gone should succeed.
    rmdir "$bad" || bail "cannot unblock CAF file"
    /bin/sh "$src/expire/expirerm.in" remove.list >out 2>err
    ok "$when: retry succeeds" test "$?" -eq 0
    ok "$when: archive the list" cmp -s expected log/expire.list
    ok "$when: promote the tombstones" cmp -s expected db/expireover.tombstone
    rm -f db/expireover.tombstone log/mail log/expire.list
done
