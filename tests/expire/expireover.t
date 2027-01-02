#! /bin/sh
# A failed history open must not remove overview for a live article.  With
# only storage methods that are cheap to check, history is not needed.
# A failed cancellation must leave enough overview to retry.

. "${C_TAP_SOURCE:-.}/tap/libtap.sh"
plan 45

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
# history.  Enable group expiry and tombstones if requested.  Store
# article 1 and add its matching overview record.
setup() {
    mkdir "$work/$1" || bail "cannot create $1"
    cd "$work/$1" || bail "cannot enter $1"
    mkdir db etc spool ov-tmp || bail "cannot create test directories"
    cp "$2" etc/storage.conf || bail "cannot copy storage.conf"
    INNCONF="$work/$1/etc/inn.conf"
    export INNCONF
    # expire changes to the history directory before checking the spool.
    sed -e '/^pathnews:/d' -e '/^patharticles:/d' "$data/etc/inn-tdx.conf" \
        >"$INNCONF" || bail "cannot copy inn.conf"
    cat >>"$INNCONF" <<EOF
pathnews: "$work/$1"
patharticles: "$work/$1/spool"
runasuser: "$user"
runasgroup: "$group"
groupbaseexpiry: ${3:-false}
expiretombstone: ${4:-false}
overcachesize: 1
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

# Follow news.daily's order with group expiry and no tombstone log.
# Block the primary path with ENOTDIR, even when running as root.
setup lookup "$data/etc/storage.conf" true
printf '%s\n' '/remember/:10' '*:A:0:0:0' >etc/expire.ctl
"$root/expire/makehistory" -s 10 || bail "cannot create history"
mv spool/example/test saved && : >spool/example/test \
    || bail "cannot block the article path"
"$expireover" -s -q -z remove.list >log 2>&1
ok "report the failed spool check" test "$?" -eq 1
ok "identify the inaccessible token" grep -Fq "$token" log
ok "leave the article off the removal list" test ! -s remove.list
ok "keep overview when the spool check fails" check_overview
"$root/expire/expire" -n >log 2>&1
ok "report the failed history-side spool check" test "$?" -eq 1
ok "identify the token in the history scan" grep -Fq "$token" log
ok_program "retain the token for the next run" 0 "$token" \
    "$root/expire/grephistory" '<example-1@example.com>'
rm spool/example/test && mv saved spool/example/test \
    || bail "cannot restore the article path"
ok "retry with the normal history lookup" "$expireover" -q
ok "retry removes the article" test ! -e spool/example/test/1
ok "retry removes overview" \
    test "$("$tdxutil" -O -n example.test -a 1)" = "Article not found"

# A failed unlink of a crosspost link must leave the primary article and
# its overview available for retry.  A regular file in the path causes
# ENOTDIR even as root.  The next article in the group should still expire.
helper="$root/tests/expire/delayrm-test"
for mode in default earliest; do
    setup "$mode" "$data/etc/storage.conf" true true
    printf '%s\n' 'example.test 3 1 y' 'example.config 2 1 y' >db/active
    echo '*:A:0:0:0' >etc/expire.ctl
    "$tdxutil" -c -n example.config || bail "cannot create second group"
    blocked=$("$root/frontends/sm" -s <"$data/articles/3") \
        || bail "cannot store crosspost"
    other=$("$root/frontends/sm" -s <"$data/articles/4") \
        || bail "cannot store later article"
    sed -n -e "/Xref: .* example[.]test:2/s/^/$blocked 1120456320 /p" \
        -e "/Xref: .* example[.]test:3/s/^/$other 1120456320 /p" \
        "$data/overview/1-4" >input
    "$root/backends/overchan" input || bail "cannot add overview"
    mv spool/example/config saved && : >spool/example/config \
        || bail "cannot block the crosspost link"

    set -- "$expireover" -s -q
    if [ "$mode" = earliest ]; then
        set -- "$@" -e
    fi
    "$@" >log 2>&1
    ok "$mode: report the failed cancellation" test "$?" -eq 1
    ok "$mode: identify the failed token" grep -Fq "$blocked" log
    ok "$mode: retain the primary article" test -f spool/example/test/2
    ok_program "$mode: retain overview for retry" 0 present \
        "$helper" lookup example.test 2
    ok "$mode: remove the later article" test ! -e spool/example/test/3
    ok_program "$mode: drop the later overview" 0 absent \
        "$helper" lookup example.test 3
    ok "$mode: record the successful cancellation" \
        grep -Fxq "$other" db/expireover.tombstone
    ok_program "$mode: omit the failed cancellation" 1 "" \
        grep -Fx "$blocked" db/expireover.tombstone

    rm spool/example/config && mv saved spool/example/config \
        || bail "cannot restore the crosspost link"
    ok "$mode: retry expiration" "$@"
    ok "$mode: retry removes the primary" test ! -e spool/example/test/2
    ok "$mode: retry removes the link" test ! -e spool/example/config/2
    ok_program "$mode: retry drops overview" 0 absent \
        "$helper" lookup example.test 2
    ok "$mode: retry records the cancellation" \
        grep -Fxq "$blocked" db/expireover.tombstone
done
