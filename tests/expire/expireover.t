#! /bin/sh
# A failed history open must not remove overview for a live article.

. "${C_TAP_SOURCE:-.}/tap/libtap.sh"
plan 5

root=$(cd "${C_TAP_BUILD:-.}/.." && pwd) || bail "cannot find build tree"
data=$(cd "${C_TAP_SOURCE:-.}/data" && pwd) || bail "cannot find test data"
expireover="$root/expire/expireover"
tdxutil="$root/storage/tradindexed/tdx-util"
work=$(mktemp -d "${TMPDIR:-/tmp}/expireover.XXXXXXXX") || bail "mktemp failed"
work=$(cd "$work" && pwd) || bail "cannot find temporary directory"
trap 'rm -rf "$work"; finish' 0
cd "$work" || bail "cannot enter temporary directory"
mkdir db etc spool ov-tmp || bail "cannot create test directories"
cp "$data/etc/storage.conf" etc/ || bail "cannot copy storage.conf"
user=$(id -un) || bail "cannot determine user"
group=$(id -gn) || bail "cannot determine group"
INNCONF="$work/etc/inn.conf"
export INNCONF
cp "$data/etc/inn-tdx.conf" "$INNCONF" || bail "cannot copy inn.conf"
cat >>"$INNCONF" <<EOF
runasuser: "$user"
runasgroup: "$group"
groupbaseexpiry: false
pathhistory: "$work/missing"
EOF

# Store article 1 in tradspool and add its matching overview record.
echo 'example.test 0000000001 0000000001 y' >db/active
token=$("$root/frontends/sm" -s <"$data/articles/1") || bail "cannot store article"
"$tdxutil" -c -n example.test || bail "cannot create overview group"
sed -n "/Xref: .* example[.]test:1/s/^/$token 1120456320 /p" \
    "$data/overview/1-4" >input
test -s input || bail "cannot find overview record"
"$root/backends/overchan" input || bail "cannot add overview record"

check_overview() {
    "$tdxutil" -O -n example.test -a 1 >output && cmp input output
}
check_overview || bail "cannot retrieve initial overview record"

status=0
"$expireover" >log 2>&1 || status=$?
ok "missing history stops expiration" test "$status" -eq 1
ok "diagnostic identifies history" grep -q "can't open history" log
ok "failed open leaves overview intact" check_overview
ok_program "explicit spool checks work without history" 0 "" "$expireover" -s
ok "the article is still in overview" check_overview
