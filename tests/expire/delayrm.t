#! /bin/sh
# A partial removal list must never allow a complete tombstone log to be
# promoted.  Exercise real expiry, storage, and removal with injected I/O
# failures at the producer's write, buffered flush, and close.

. "${C_TAP_SOURCE:-.}/tap/libtap.sh"
plan 55

root=$(cd "${C_TAP_BUILD:-.}/.." && pwd) || bail "cannot find build tree"
data=$(cd "${C_TAP_SOURCE:-.}/data" && pwd) || bail "cannot find test data"
work=$(mktemp -d "${TMPDIR:-/tmp}/delayrm.XXXXXXXX") || bail "mktemp failed"
work=$(cd "$work" && pwd) || bail "cannot find temporary directory"
trap 'rm -rf "$work"; finish' 0
user=$(id -un) || bail "cannot determine user"
group=$(id -gn) || bail "cannot determine group"
tdxutil="$root/storage/tradindexed/tdx-util"
expirerm="$data/../../expire/expirerm.in"
mkdir "$work/bin" || bail "cannot create bin"
cat >"$work/bin/mail" <<'EOF'
#!/bin/sh
cat >"$MAIL_LOG"
EOF
chmod +x "$work/bin/mail" || bail "cannot prepare mail stub"
PATH="$root/expire:$PATH"
MAILCMD="$work/bin/mail"
NEWSMASTER=test.invalid
export PATH MAILCMD NEWSMASTER

for mode in normal early late close tombstone; do
    mkdir "$work/$mode" || bail "cannot create $mode"
    cd "$work/$mode" || bail "cannot enter $mode"
    mkdir db etc spool ov-tmp logs || bail "cannot create test directories"
    cp "$data/etc/storage.conf" etc/storage.conf \
        || bail "cannot copy storage.conf"
    INNCONF="$work/$mode/etc/inn.conf"
    cp "$data/etc/inn-tdx.conf" "$INNCONF" || bail "cannot copy inn.conf"
    cat >>"$INNCONF" <<EOF
runasuser: "$user"
runasgroup: "$group"
groupbaseexpiry: true
expiretombstone: true
EOF
    SPOOL="$work/$mode/spool"
    PATHDB="$work/$mode/db"
    MOST_LOGS="$work/$mode/logs"
    MAIL_LOG="$work/$mode/mail.log"
    export INNCONF SPOOL PATHDB MOST_LOGS MAIL_LOG
    printf '%s\n' 'example.test 1 1 y' 'example.config 1 1 y' >db/active
    echo '*:A:0:0:0' >etc/expire.ctl
    for pair in '1 test' '2 config'; do
        set -- $pair
        token=$("$root/frontends/sm" -s <"$data/articles/$1") \
            || bail "cannot store article $1"
        "$tdxutil" -c -n "example.$2" || bail "cannot create overview group"
        sed -n "/Xref: .* example[.]$2:1/s/^/$token 1120456320 /p" \
            "$data/overview/1-4" >input
        test -s input || bail "cannot find overview record"
        "$root/backends/overchan" input || bail "cannot add overview record"
    done

    status=0
    INN_TEST_DELAYRM="$mode" "$root/tests/expire/delayrm-test" \
        -s -z "$work/$mode/remove.list" >log 2>&1 || status=$?
    expected=1
    case "$mode" in
    normal | tombstone) expected=0 ;;
    esac
    ok "$mode: expireover reports output status" \
        test "$status" -eq "$expected"
    if [ "$expected" -eq 1 ]; then
        ok "$mode: report attempted removals" \
            grep -q '^Removals attempted ' log
        ok "$mode: report selected entries" \
            grep -q '^Index entries selected ' log
    else
        ok "$mode: report article count" grep -q '^Articles dropped ' log
        ok "$mode: report overview count" \
            grep -q '^Overview index dropped ' log
    fi
    echo example/test/1 >expected.list
    case "$mode" in
    normal | close | tombstone) echo example/config/1 >>expected.list ;;
    esac
    ok "$mode: persisted removal paths" cmp -s expected.list remove.list
    if [ "$mode" = early ]; then
        ok "$mode: error reaches the write path" \
            grep -q "can't write to -z file" log
    else
        ok "$mode: second article awaits delayed removal" \
            test -f spool/example/config/1
    fi
    if [ "$mode" = normal ]; then
        ok "$mode: complete list retains pending tombstones" \
            test -f db/expireover.tombstone.NEW
    else
        ok "$mode: failed list invalidates pending tombstones" \
            test ! -e db/expireover.tombstone.NEW
    fi

    status=0
    /bin/sh "$expirerm" remove.list >rm.log 2>&1 || status=$?
    ok "$mode: expirerm removes the persisted subset" test "$status" -eq 0
    ok "$mode: first article is removed" test ! -e spool/example/test/1
    if [ "$mode" = early ] || [ "$mode" = late ]; then
        ok "$mode: article missing from the list remains live" \
            test -f spool/example/config/1
    else
        ok "$mode: second article is removed" test ! -e spool/example/config/1
    fi
    if [ "$mode" = normal ]; then
        ok "$mode: successful output allows promotion" \
            test -f db/expireover.tombstone
    else
        ok "$mode: failed output cannot be promoted" \
            test ! -e db/expireover.tombstone
    fi
    ok "$mode: the successful removal sends no mail" test ! -e "$MAIL_LOG"
done
