#! /bin/sh
# A failed history open must not remove overview for a live article.  With
# only storage methods that are cheap to check, history is not needed.  The
# groups in a part of the active file that cannot be read are not deleted ones.

. "${C_TAP_SOURCE:-.}/tap/libtap.sh"
plan 17

root=$(cd "${C_TAP_BUILD:-.}/.." && pwd) || bail "cannot find build tree"
data=$(cd "${C_TAP_SOURCE:-.}/data" && pwd) || bail "cannot find test data"
expireover="$root/expire/expireover"
tdxutil="$root/storage/tradindexed/tdx-util"
work=$(mktemp -d "${TMPDIR:-/tmp}/expireover.XXXXXXXX") || bail "mktemp failed"
work=$(cd "$work" && pwd) || bail "cannot find temporary directory"
trap 'rm -rf "$work"; finish' 0
user=$(id -un) || bail "cannot determine user"
group=$(id -gn) || bail "cannot determine group"

check_overview() {
    "$tdxutil" -O -n example.test -a 1 >output && cmp input output
}

# Set up a news tree in $work/$1 that uses the storage.conf in $2 and has no
# history.  Store article 1 and add its matching overview record.
setup() {
    mkdir "$work/$1" || bail "cannot create $1"
    cd "$work/$1" || bail "cannot enter $1"
    mkdir db etc spool ov-tmp || bail "cannot create test directories"
    cp "$2" etc/storage.conf || bail "cannot copy storage.conf"
    INNCONF="$work/$1/etc/inn.conf"
    export INNCONF
    cp "$data/etc/inn-tdx.conf" "$INNCONF" || bail "cannot copy inn.conf"
    cat >>"$INNCONF" <<EOF
runasuser: "$user"
runasgroup: "$group"
groupbaseexpiry: false
overcachesize: 1
pathhistory: "$work/missing"
EOF
    echo 'example.test 0000000001 0000000001 y' >db/active
    token=$("$root/frontends/sm" -s <"$data/articles/1") \
        || bail "cannot store article"
    "$tdxutil" -c -n example.test || bail "cannot create overview group"
    sed -n "/Xref: .* example[.]test:1/s/^/$token 1120456320 /p" \
        "$data/overview/1-4" >input
    test -s input || bail "cannot find overview record"
    "$root/backends/overchan" input || bail "cannot add overview record"
    check_overview || bail "cannot retrieve initial overview record"
}

# The test storage.conf stores article 1 in tradspool, which is expensive
# to check.
setup tradspool "$data/etc/storage.conf"
status=0
"$expireover" >log 2>&1 || status=$?
ok "missing history stops expiration" test "$status" -eq 1
ok "diagnostic identifies history" grep -q "can't open history" log
ok "failed open leaves overview intact" check_overview
ok_program "explicit spool checks work without history" 0 "" "$expireover" -s
ok "the article is still in overview" check_overview

# timecaf is cheap to check, so expireover checks the spool directly.
cat >"$work/timecaf.conf" <<EOF
method timecaf {
    newsgroups: *
    class: 0
}
EOF
setup timecaf "$work/timecaf.conf"
ok_program "cheap spool checks do not need history" 0 "" "$expireover"
ok "the timecaf article is still in overview" check_overview
"$root/frontends/sm" -d "$token" || bail "cannot remove article"
ok_program "expiration runs again without history" 0 "" "$expireover"
ok "a removed article leaves overview" \
    test "$("$tdxutil" -O -n example.test -a 1)" = "Article not found"

# Overview methods other than tradindexed purge the groups that expireover did
# not find in active.  Store an article in each of two groups with buffindexed.
# The path of a buffer must be short, so give a relative one.  makehistory
# changes to the directory of the history file, so run all programs there.
purge="$work/purge"
mkdir "$purge" || bail "cannot create purge"
cd "$purge" || bail "cannot enter purge"
mkdir db etc run spool tmp spool/articles spool/overview \
    || bail "cannot create test directories"
cp "$data/etc/storage.conf" etc || bail "cannot copy storage.conf"
echo '*:A:never:never:never' >etc/expire.ctl
echo '0:buffer:1024' >etc/buffindexed.conf
cd db || bail "cannot enter db"
INNCONF="$purge/etc/inn.conf"
cat >"$INNCONF" <<EOF
domain: news.example.com
mta: "/usr/sbin/sendmail -oi -oem %s"
hismethod: hisv6
enableoverview: true
ovmethod: buffindexed
groupbaseexpiry: true
runasuser: "$user"
runasgroup: "$group"
pathnews: "$purge"
pathtmp: "$purge/tmp"
EOF
printf 'example.%s 0000000001 0000000001 y\n' first last >active.good
cp active.good active
for name in first last; do
    sed -e "s/example[.]test/example.$name/" -e "s/<example-1@/<$name@/" \
        "$data/articles/1" | "$root/frontends/sm" -s >/dev/null \
        || bail "cannot store article"
done

# Create the overview of both groups anew.
create_overview() {
    cp active.good active
    rm -f group.index history*
    dd if=/dev/zero of=buffer bs=1024 count=1024 2>/dev/null \
        || bail "cannot create overview buffer"
    "$root/expire/makehistory" -O || bail "cannot create overview"
}

# Expire with the active file as it is, and count the records of all groups.
expire_and_count() {
    sleep 2
    "$expireover" -s -q >log 2>&1
    cp active.good active
    "$root/backends/inndf" -n
}

create_overview
ok_program "both groups have overview" 0 "2 overview records stored" \
    "$root/backends/inndf" -n
printf 'example.first 0000000001 0000000001 y\nexample.last 1 1 y' >active
ok_program "a last line without newline does not purge its group" 0 \
    "2 overview records stored" expire_and_count
ok "the unread line is reported" grep -q "can't be read completely" log
create_overview
{
    sed 1q active.good
    printf 'example.last '
    dd if=/dev/zero bs=1024 count=256 2>/dev/null | tr '\0' 0
    echo '1 0000000001 y'
} >active
ok_program "a last line that is too long does not purge its group" 0 \
    "2 overview records stored" expire_and_count
ok "the overlong line is reported" grep -q "can't be read completely" log
create_overview
: >active
ok_program "an empty active file does not purge all groups" 0 \
    "2 overview records stored" expire_and_count
ok "the empty file is reported" grep -q "active file is empty" log
create_overview
sed 1q active.good >active
ok_program "a deleted group is purged" 0 "1 overview records stored" \
    expire_and_count
