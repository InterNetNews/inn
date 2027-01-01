#! /bin/sh
# Recover a removal list while a different batch has pending tombstones.

. "${C_TAP_SOURCE:-.}/tap/libtap.sh"
plan 13
root=$(cd "${C_TAP_BUILD:-.}/.." && pwd) || bail "cannot find build tree"
src=$(cd "${C_TAP_SOURCE:-.}/.." && pwd) || bail "cannot find sources"
work=$(mktemp -d "${TMPDIR:-/tmp}/expirerm.XXXXXXXX") || bail "mktemp failed"
work=$(cd "$work" && pwd) || bail "cannot find work directory"
trap 'rm -rf "$work"; finish' 0
cd "$work" || bail "cannot enter work directory"
mkdir db logs spool spool/group || bail "mkdir failed"
export SPOOL="$work/spool" PATHDB="$work/db" MOST_LOGS="$work/logs"
export PATH="$root/expire:$PATH" MAILCMD="$work/mail" NEWSMASTER=test.invalid
printf '%s\n' '#! /bin/sh' 'cat >"$MOST_LOGS/mail"' >mail
chmod +x mail || bail "cannot set up mail stub"
expirerm="$src/expire/expirerm.in"
echo pending >db/expireover.tombstone.NEW
echo previous >db/expireover.tombstone
touch spool/group/1 spool/group/2 spool/group/3
printf 'group/1\ngroup/2\n' >logs/expire.rm.1
printf 'group/3\n' >logs/expire.rm.2

# Already-removed articles are harmless on retry.
rm spool/group/1
ok "process a saved list" /bin/sh "$expirerm" -r logs/expire.rm.1
ok "remove its remaining article" test ! -e spool/group/2
ok "archive the recovered list" test -s logs/expire.list
ok "leave the other article alone" test -f spool/group/3
ok_program "leave pending tombstones for verification" \
    0 pending cat db/expireover.tombstone.NEW
ok_program "preserve unconsumed tombstones" \
    0 previous cat db/expireover.tombstone

# The next list belongs to the pending log.
ok "process the current list" /bin/sh "$expirerm" logs/expire.rm.2
ok "remove the current article" test ! -e spool/group/3
ok_program "publish the current log" 0 pending cat db/expireover.tombstone

# An interrupted write of group/34 can leave a plausible group/3.
touch spool/group/2 spool/group/3
printf 'group/2\ngroup/3' >incomplete
/bin/sh "$expirerm" -r incomplete
ok "refuse an incomplete final line" test "$?" -eq 1
ok "retain the list" test -s incomplete
ok "leave the first article" test -f spool/group/2
ok "leave the article named by the partial line" test -f spool/group/3
