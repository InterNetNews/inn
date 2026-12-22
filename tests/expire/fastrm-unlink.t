#! /bin/sh
# Failed path removals must retain the batch and its pending tombstones.

srcdir=${C_TAP_SOURCE:-.}
. "$srcdir/tap/libtap.sh"
srcdir=$(cd "$srcdir" && pwd) || bail "cannot find source directory"
builddir=${C_TAP_BUILD:-.}
builddir=$(cd "$builddir" && pwd) || bail "cannot find build directory"
FASTRM_TEST=${FASTRM:-$builddir/../expire/fastrm}
export FASTRM_TEST
test -x "$FASTRM_TEST" || bail "cannot find fastrm"

tmpdir=${TMPDIR:-/tmp}
tmpdir=${tmpdir%/}
work=$(mktemp -d "$tmpdir/fastrm-unlink.XXXXXXXX") || bail "mktemp failed"
cleanup() {
    chmod u+w "$work/spool/locked" 2>/dev/null
    rm -rf "$work"
}
trap cleanup 0
mkdir -p "$work/spool/locked" "$work/spool/good" "$work/bin" \
    "$work/db" "$work/log" || bail "mkdir failed"
: >"$work/spool/locked/1"
: >"$work/spool/good/1"
chmod 555 "$work/spool/locked" || bail "chmod failed"
if test -w "$work/spool/locked"; then
    skip_all "directory permissions are not enforced for this user"
fi

plan 13
trap 'cleanup; finish' 0

# Run the real expirerm body with test paths and a local mail stub.
cat >"$work/bin/fastrm" <<'EOF'
#! /bin/sh
exec "$FASTRM_TEST" "$@"
EOF
cat >"$work/bin/mail" <<'EOF'
#! /bin/sh
cat >"$MAIL_LOG"
EOF
chmod +x "$work/bin/fastrm" "$work/bin/mail" || bail "chmod failed"
PATH="$work/bin:$PATH"
SPOOL="$work/spool"
PATHDB="$work/db"
MOST_LOGS="$work/log"
MAILCMD="$work/bin/mail"
MAIL_LOG="$work/mail"
NEWSMASTER=test.invalid
export PATH SPOOL PATHDB MOST_LOGS MAILCMD MAIL_LOG NEWSMASTER

printf '%s\n' good/1 locked/1 good/missing >"$work/remove.list"
printf '%s\n' '# inn-tombstone v1' \
    '@050000000001000000000000000100000000@' >"$work/expected.tokens"
cp "$work/expected.tokens" "$PATHDB/expireover.tombstone.NEW"
expirerm="$srcdir/../expire/expirerm.in"
/bin/sh "$expirerm" "$work/remove.list" >"$work/out" 2>"$work/err"
status=$?
ok "expirerm reports the failed unlink" test "$status" -eq 1
ok "fastrm identifies the unlink failure" grep -Fq "can't unlink" "$work/err"
ok "the failed removal leaves its file" test -f "$SPOOL/locked/1"
ok "other files in the batch are removed" test ! -e "$SPOOL/good/1"
ok "the failed batch is retained" test -f "$work/remove.list"
ok "pending tombstones are retained" test -f "$PATHDB/expireover.tombstone.NEW"
ok "failed removals are not confirmed" test ! -e "$PATHDB/expireover.tombstone"

# Retry the entire batch after repairing permissions. Already removed and
# nonexistent files are harmless, so a successful retry can promote the log.
chmod 755 "$SPOOL/locked" || bail "chmod failed"
/bin/sh "$expirerm" "$work/remove.list" >"$work/out" 2>"$work/err"
status=$?
ok "the repaired batch succeeds" test "$status" -eq 0
ok "retry removes the remaining file" test ! -e "$SPOOL/locked/1"
ok "retry ignores files already removed" test ! -s "$work/err"
ok "the successful batch is archived" test -f "$MOST_LOGS/expire.list"
ok "successful removal promotes the tombstones" \
    cmp -s "$work/expected.tokens" "$PATHDB/expireover.tombstone"
ok "the pending log has been renamed" test ! -e "$PATHDB/expireover.tombstone.NEW"
