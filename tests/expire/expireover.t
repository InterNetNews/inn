#! /bin/sh
# A failed history open must not remove overview for a live article.  With
# only storage methods that are cheap to check, history is not needed.

. "${C_TAP_SOURCE:-.}/tap/libtap.sh"
plan 14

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
groupbaseexpiry: ${3:-false}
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

# rc.news retries every outstanding removal list.  A successful retry of
# an older list must leave the current batch's tombstone pending.
setup delayed "$work/timecaf.conf" true
echo 'expiretombstone: true' >>"$INNCONF"
printf '/remember/:0\n*:A:0:1:1\n' >etc/expire.ctl
old="$work/expire.rm.1"
current="$work/expire.rm.2"
"$expireover" -q -z "$current" || bail "cannot prepare delayed removal"
ok "expireover queues the article" grep -q "$token" "$current"

# Run the script template with local settings in place of innshellvars.
PATH="$root/expire:$PATH"
SPOOL="$work/delayed"
PATHDB="$SPOOL/db"
MOST_LOGS="$work"
MAILCMD=true
export PATH SPOOL PATHDB MOST_LOGS MAILCMD
expirerm="$data/../../expire/expirerm.in"
touch other
echo other >"$old"
sh "$expirerm" "$old" || bail "cannot retry old removal list"
ok "the old list was processed" test ! -f other
ok "the current tombstone remains pending" \
    grep -q "$token" db/expireover.tombstone.NEW
ok "the old retry publishes no tombstone" test ! -f db/expireover.tombstone
sh "$expirerm" "$current" || bail "cannot process current removal list"
ok "the matching list publishes the tombstone" \
    grep -q "$token" db/expireover.tombstone
