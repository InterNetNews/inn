#! /bin/sh
# Check that CNFS cancel refusals leave history and report incomplete cleanup.

. "${C_TAP_SOURCE:-.}/tap/libtap.sh"
plan 10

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

i=1
while [ "$i" -le 5 ]; do
    {
        printf 'Path: example.com!not-for-mail\n'
        printf 'Newsgroups: example.test\n'
        printf 'Xref: example.com example.test:%s\n' "$i"
        if [ "$i" -ne 3 ]; then
            printf 'Message-ID: <cnfs-%s@example.com>\n' "$i"
        fi
        printf 'Subject: Article %s\nFrom: a@example.com\n\nBody %s\n' \
            "$i" "$i"
    } >article
    token=$("$root/frontends/sm" -s <article) \
        || bail "cannot store article $i"
    case "$i" in
    2) token2=$token ;;
    3) token3=$token ;;
    4) token4=$token ;;
    esac
    i=$((i + 1))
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
ok "expire retains the previous-cycle history entry" \
    grep -q "$token2" history
ok "expire retains the article at the free pointer" \
    grep -q "$token4" history
ok "expire counts only articles it removed" \
    grep -q 'Articles dropped[[:space:]]*1$' expire.out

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
