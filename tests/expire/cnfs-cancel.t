#! /bin/sh
# Check that CNFS cancel refusals leave history and report incomplete cleanup.

. "${C_TAP_SOURCE:-.}/tap/libtap.sh"
plan 18

root=$(cd "${C_TAP_BUILD:-.}/.." && pwd) || bail "cannot find build tree"
# CNFS buffer paths are limited to 63 characters.  macOS's TMPDIR can
# already be longer than that, so use a short path for the fixture.
work=$(mktemp -d /tmp/cnfs-cancel.XXXXXXXX) \
    || bail "cannot create temporary directory"
trap 'rm -rf "$work"; finish' 0
user=$(id -un) || bail "cannot determine user"
group=$(id -gn) || bail "cannot determine group"

cat >"$work/inn.conf" <<EOF
domain: news.example.com
mta: "/usr/sbin/sendmail -oi -oem %s"
hismethod: hisv6
enableoverview: false
wireformat: true
groupbaseexpiry: false
pathnews: "$work"
pathhistory: "$work"
pathdb: "$work"
pathetc: "$work"
patharticles: "$work"
runasuser: "$user"
runasgroup: "$group"
EOF
cat >"$work/storage.conf" <<EOF
method cnfs {
    newsgroups: *
    class: 1
    options: META
}
EOF
cat >"$work/cycbuff.conf" <<EOF
cycbuff:BUFF:$work/buff:36
metacycbuff:META:BUFF
EOF
printf '/remember/:0\n*:0:1:1\n' >"$work/expire.ctl"
dd if=/dev/zero of="$work/buff" bs=1024 count=36 2>/dev/null \
    || bail "cannot create CNFS buffer"

INNCONF="$work/inn.conf"
INN_TESTSUITE=1
export INNCONF INN_TESTSUITE
cd "$work" || bail "cannot enter temporary directory"

store_article() {
    {
        printf 'Path: example.com!not-for-mail\n'
        printf 'Newsgroups: example.test\n'
        printf 'Xref: example.com example.test:%s\n' "$1"
        if [ "$1" -ne 3 ]; then
            printf 'Message-ID: <cnfs-%s@example.com>\n' "$1"
        fi
        printf 'Subject: Article %s\nFrom: a@example.com\n\nBody %s\n' \
            "$1" "$1"
    } | "$root/frontends/sm" -s
}

for i in 1 2 3 4 5; do
    token=$(store_article "$i") || bail "cannot store article $i"
    case "$i" in
    2) token2=$token ;;
    3) token3=$token ;;
    4) token4=$token ;;
    esac
done

result=0
"$root/expire/makehistory" -s 100 -b 2>makehistory.err || result=$?
ok "makehistory reports a refused removal" test "$result" -eq 1
ok "makehistory names the failed token" \
    grep -q "cannot remove malformed article $token3" makehistory.err
check_retrievable() {
    "$root/frontends/sm" -q "$1" >/dev/null
}
ok "the malformed article remains retrievable" \
    check_retrievable "$token3"

"$root/expire/expire" -N -n -w 2 -v 1 >expire.out 2>expire.err \
    || bail "expire failed"
ok "expire reports the refused cancellation" \
    grep -q "cannot unlink $token2" expire.err
ok "expire retains the article at the free pointer" \
    grep -q "$token2" history
ok "expire retains the previous-cycle history entry" \
    grep -q "$token4" history
ok "expire counts only articles it removed" \
    grep -q 'Articles dropped[[:space:]]*1$' expire.out

# Store another current-cycle article and try delayed removal.  The next
# history pass must distinguish the successful cancellation from the refusal.
token6=$(store_article 6) || bail "cannot store article 6"
"$root/expire/makehistory" -s 100 2>makehistory.err || bail "cannot rebuild"
"$root/expire/expire" -N -n -w 2 -v 1 -z "$work/list" >delayed.out \
    || bail "delayed expire failed"
ok "expire queues the previous-cycle token" grep -q "$token4" list
ok "expire defers the current-cycle cancellation" check_retrievable "$token6"
ok "queued cancellations do not count as removals" \
    grep -q 'Articles dropped[[:space:]]*0$' delayed.out
ok "history still contains the queued current-cycle token" \
    grep -q "$token6" history
result=0
"$root/expire/fastrm" -e "$work" <list 2>fastrm.err || result=$?
ok "fastrm reports the partial failure" test "$result" -eq 1
ok "fastrm identifies the refused token" grep -q "$token4" fastrm.err
"$root/expire/expire" -n || bail "cannot recheck the spool"
ok "the failed cancellation stays in history" grep -q "$token4" history
ok "the successful cancellation leaves history on the next check" \
    sh -c '! grep -q "$1" history' sh "$token6"

# A site may remove CNFS from storage.conf while old tokens remain in
# history.  Keep expire's existing treatment of uninitialized methods.
cat >storage.conf <<EOF
method trash {
    newsgroups: *
    class: 0
}
EOF
: >cycbuff.conf
"$root/expire/expire" -N -n -w 2 -v 1 >uninit.out 2>uninit.err
ok "expire completes with an uninitialized storage method" test "$?" -eq 0
ok "expire drops history for uninitialized storage methods" \
    test ! -s history
ok "expire does not report an unlink failure for that method" \
    sh -c '! grep -q "cannot unlink" uninit.err'
