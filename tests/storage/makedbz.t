#! /bin/sh
# Exercise makedbz path selection and look up records in the rebuilt indexes.

. "${C_TAP_SOURCE:-.}/tap/libtap.sh"
plan 24

root=$(cd "${C_TAP_BUILD:-.}/.." && pwd) || bail "cannot find build tree"
makedbz="$root/expire/makedbz"
grephistory="$root/expire/grephistory"
work=$(mktemp -d "${TMPDIR:-/tmp}/makedbz.XXXXXXXX") || bail "mktemp failed"
work=$(cd "$work" && pwd) || bail "cannot find temporary directory"
trap 'rm -rf "$work"; finish' 0
cd "$work" || bail "cannot enter temporary directory"
mkdir db relative absolute || bail "cannot create history directories"
user=$(id -un) || bail "cannot determine user"
group=$(id -gn) || bail "cannot determine group"
cat >inn.conf <<EOF
domain: news.example.com
mta: "/usr/sbin/sendmail -oi -oem %s"
hismethod: hisv6
enableoverview: false
pathnews: "$work"
runasuser: "$user"
runasgroup: "$group"
EOF
INNCONF="$work/inn.conf"
export INNCONF

# This Message-ID and its history hash are also used by lib/hash.
msgid='<87is2w1u6i.fsf@windlord.stanford.edu>'
hash=A0D432DC9718979BEFB4ACADA4BAD863
token=@0502000005A4000000010000000000000000@
printf '[%s]\t1120456320~-~1120456320\t%s\n' "$hash" "$token" >db/history
cp db/history relative/history && cp db/history absolute/history \
    || bail "cannot copy history text"

rebuild_and_lookup() {
    dir=$1
    shift
    "$makedbz" "$@" || return 1
    if [ "$dir" = db ]; then
        set --
    else
        set -- -f "$dir/history"
    fi
    actual=$("$grephistory" "$@" "$msgid") && test "$actual" = "$token"
}

stages_index() {
    base=$1
    shift
    "$makedbz" -s 10 "$@" && test -s "$base.n.dir" && test ! -e "$base.n"
}

ok "default rebuild stages history.n" stages_index db/history
ok "staging leaves the live index alone" test ! -e db/history.dir
ok "bare -f history rebuilds in pathhistory" \
    rebuild_and_lookup db -s 10 -f history
ok "relative -f uses the old index sizing from pathhistory" \
    rebuild_and_lookup relative -f relative/history
ok "absolute -f rebuilds beside the named text" \
    rebuild_and_lookup absolute -s 10 -f "$work/absolute/history"

rm -f db/history.n.dir db/history.dir
ok "full default path also stages history.n" \
    stages_index db/history -f "$work/db/history"
ok "-o rebuilds the live index" rebuild_and_lookup db -o -s 10

# Seed an oversized index with <seed@example.invalid>.  The rebuild must
# retain its sizing and index the record added afterwards.
reuse_live_index() {
    sed "s/$hash/80950B8D0697517BE8FAFD3DADF95B48/" relative/history \
        >db/history || return 1
    "$makedbz" -o -s 100000 || return 1
    size=$(awk 'NR == 1 { print $3 }' db/history.dir) || return 1
    cat relative/history >>db/history || return 1
    rebuild_and_lookup db "$@" \
        && test "$(awk 'NR == 1 { print $3 }' db/history.dir)" = "$size"
}

ln -s db db-alias || bail "cannot create directory alias"
ok "-o reuses the live index sizing" reuse_live_index -o
ok "-o with the full configured path reuses the live index sizing" \
    reuse_live_index -o -f "$work/db/history"
ok "bare -f history reuses the live index sizing" reuse_live_index -f history
ok "relative -f db/history reuses the live index sizing" \
    reuse_live_index -f db/history
ok "a directory alias reuses the live index sizing" \
    reuse_live_index -f db-alias/history

# A separate output can have stale links to the live index files.
replace_linked_index() {
    "$makedbz" -o -s 10 && cp db/history.dir live.dir \
        && rm -f relative/history.dir \
        && ln db/history.dir relative/history.dir \
        && rebuild_and_lookup relative -f relative/history \
        && cmp live.dir db/history.dir
}
ok "rebuilding a separate index preserves the live sizing file" \
    replace_linked_index

reject_path() {
    ! "$makedbz" -s 10 -f "$1" 2>error \
        && grep -F "history path '$1' has no filename" error >/dev/null
}
ok "directory without a filename is rejected" reject_path relative/
ok "empty filename is rejected" reject_path ''

# Malformed lines must not prevent indexing the lines after them.
{
    echo 'no field separator'
    sed 's/A0/XX/' relative/history
    awk 'BEGIN { for (i = 0; i < 4000; i++) printf "0123456789"; print "" }'
    cat relative/history
} >absolute/history || bail "cannot create malformed history"
ok "malformed lines are skipped" \
    rebuild_and_lookup absolute -i -f "$work/absolute/history"
cat >expected <<EOF
makedbz: no size specified, using 4
makedbz: line 1 is malformed
makedbz: line 2 is malformed
makedbz: line 3 is too long
EOF
"$makedbz" -i -f "$work/absolute/history" 2>&1 | sed 's/, skipping.*//' \
    >warnings
ok "malformed lines are reported" cmp expected warnings

# Reading the preceding newline for offset 1 takes us back to offset 0.
{
    echo
    cat relative/history
} >absolute/history || bail "cannot create history with a blank line"
ok "look up a record after a blank first line" \
    rebuild_and_lookup absolute -i -f "$work/absolute/history"

lower=$(printf '%s' "$hash" | tr 'ABCDEF' 'abcdef')
sed "s/$hash/$lower/" relative/history >absolute/history \
    || bail "cannot write history with a lowercase hash"
ok "look up a record with a lowercase hash" \
    rebuild_and_lookup absolute -i -f "$work/absolute/history"

reject_history() {
    status=0
    "$makedbz" "$@" 2>error || status=$?
    test "$status" -eq 1 && grep -F "no valid history" error >/dev/null
}

# Put the original text back after a failed rebuild to check the old index.
cp relative/history db/history || bail "cannot prepare history"
"$makedbz" -s 10 -o || bail "cannot seed the live index"
echo damaged >db/history || bail "cannot damage history"
ok "reject a history with only malformed lines" reject_history -i -o
cp relative/history db/history || bail "cannot restore history"
actual=$("$grephistory" "$msgid")
ok "a rejected history leaves the live index usable" test "$actual" = "$token"

printf 'incomplete' >db/new || bail "cannot write incomplete history"
ok "reject a history containing only an incomplete line" \
    reject_history -s 10 -f new
: >db/new || bail "cannot create empty history"
initialize_empty() {
    "$makedbz" -s 10 -f new && test -s db/new.dir
}
ok "initialize an empty history" initialize_empty

# Exercise generation of the .n name beyond the old 256-byte buffer.
component=$(printf '%0128d' 0)
longdir="$work/$component/$component"
mkdir -p "$longdir" && cp db/history "$longdir/history" \
    || bail "cannot prepare long history path"
cp inn.conf long.conf || bail "cannot create long-path configuration"
echo "pathhistory: \"$longdir\"" >>long.conf
INNCONF="$work/long.conf"
ok "long history path stages the complete name" stages_index "$longdir/history"
