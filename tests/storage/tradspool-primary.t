#! /bin/sh
# Delayed removal must find an existing primary file even when its Xref
# group name is malformed.  Keep storage tokens and acceptance unchanged.

. "${C_TAP_SOURCE:-.}/tap/libtap.sh"
plan 57

root=$(cd "${C_TAP_BUILD:-.}/.." && pwd) || bail "cannot find build tree"
data=$(cd "${C_TAP_SOURCE:-.}/data" && pwd) || bail "cannot find test data"
work=$(mktemp -d "${TMPDIR:-/tmp}/tradspool-primary.XXXXXXXX") \
    || bail "mktemp failed"
work=$(cd "$work" && pwd) || bail "cannot find temporary directory"
trap 'rm -rf "$work"; finish' 0
cd "$work" || bail "cannot enter temporary directory"
mkdir etc spool db || bail "cannot create test directories"
cp "$data/etc/inn.conf" "$data/etc/storage.conf" etc/ \
    || bail "cannot copy configuration"
cp "$data/db/active" db/ || bail "cannot copy active"
INNCONF="$work/etc/inn.conf"
# fastrm changes directory before initializing storage for token removal.
sed '/^pathnews:/d; /^patharticles:/d' "$INNCONF" >etc/config
cat >>etc/config <<EOF
pathnews: "$work"
patharticles: "$work/spool"
EOF
mv etc/config "$INNCONF" || bail "cannot set absolute storage paths"
export INNCONF
sm="$root/frontends/sm"

for pair in 'a..b:5 a/b/5' 'a.:5 a/5' '.a:5 a/5' 'a/b:5 a/b/5' ':5 5' \
    'example.config:5 example/config/5'; do
    set -- $pair
    primary=$1
    path=$2
    sed "s,^Xref: .*,Xref: news.example.com $primary example.test:3," \
        "$data/articles/1" >article
    token=$("$sm" -s <article) || bail "cannot store $primary"
    ok "$primary: accepted at the existing primary path" \
        test -f "spool/$path"
    "$sm" "$token" >retrieved || bail "cannot retrieve $primary"
    ok "$primary: token retrieves the original article" \
        cmp -s article retrieved
    "$root/tests/storage/tradspool.t" --printfiles-token "$token" \
        "$primary" example.test:3 >remove.list 2>errors \
        || bail "cannot write removal list"
    if [ "$primary" = example.config:5 ]; then
        printf '%s\n' example/config/5 example/test/3 >expected.list
    else
        printf '%s\n' "$token" >expected.list
    fi
    ok "$primary: complete removal is scheduled once" \
        cmp -s expected.list remove.list
    status=0
    "$root/expire/fastrm" -e "$work/spool" <remove.list >out 2>err \
        || status=$?
    ok "$primary: delayed removal succeeds" test "$status" -eq 0
    ok "$primary: delayed removal leaves neither file" \
        test ! -e "spool/$path" -a ! -e spool/example/test/3

    # Clean up a leftover when testing the unfixed parent, then check the
    # same token-based cancellation directly in a separate store.
    rm -f "spool/$path" spool/example/test/3
    again=$("$sm" -s <article) || bail "cannot store $primary again"
    ok "$primary: storing again returns the same token" \
        test "$again" = "$token"
    "$sm" -r "$again" || bail "cannot cancel $primary"
    ok "$primary: token cancellation removes both files" \
        test ! -e "spool/$path" -a ! -e spool/example/test/3
done

# Fail after removing one crosspost.  A directory in place of the second
# link forces unlink to fail even as root.  Cancellation must preserve the
# primary so a retry can find the remaining link, and accept the missing
# first link as already removed.
xref='a..b:5 example.test:3 example.config:4'
sed "s,^Xref: .*,Xref: news.example.com $xref," \
    "$data/articles/1" >article
token=$("$sm" -s <article) || bail "cannot store retry article"
"$root/tests/storage/tradspool.t" --printfiles-token "$token" \
    a..b:5 example.test:3 example.config:4 >remove.list 2>errors \
    || bail "cannot write retry removal list"
cp remove.list expected.list || bail "cannot save removal list"
# storage/delayrm checks that this complete list logs the token.
printf '%s\n' '# inn-tombstone v1' "$token" >expected.tokens
cp expected.tokens db/expireover.tombstone.NEW \
    || bail "cannot prepare pending tombstones"
mv spool/example/config/4 saved.link || bail "cannot save crosspost link"
mkdir spool/example/config/4 || bail "cannot block crosspost removal"

# Run the real expirerm body with test paths and a local mail stub.
mkdir bin log || bail "cannot create retry directories"
cat >bin/mail <<'EOF'
#! /bin/sh
cat >"$MAIL_LOG"
EOF
chmod +x bin/mail || bail "cannot make mail stub executable"
PATH="$root/expire:$PATH"
SPOOL="$work/spool"
PATHDB="$work/db"
MOST_LOGS="$work/log"
MAILCMD="$work/bin/mail"
MAIL_LOG="$work/mail"
NEWSMASTER=test.invalid
export PATH SPOOL PATHDB MOST_LOGS MAILCMD MAIL_LOG NEWSMASTER
expirerm="$data/../../expire/expirerm.in"
status=0
/bin/sh "$expirerm" remove.list >out 2>err || status=$?
ok "expirerm reports the failed cancellation" test "$status" -eq 1
ok "fastrm identifies the failed cancellation" \
    grep -Fq "can't cancel $token: " err
ok "failed cancellation preserves the primary article" test -f spool/a/b/5
ok "other crosspost links are removed" test ! -e spool/example/test/3
ok "the failed batch is retained" cmp -s expected.list remove.list
ok "pending tombstones are retained" \
    cmp -s expected.tokens db/expireover.tombstone.NEW
ok "failed cancellation is not confirmed" test ! -e db/expireover.tombstone
ok "the administrator is notified" test -s "$MAIL_LOG"

rmdir spool/example/config/4 || bail "cannot unblock crosspost removal"
mv saved.link spool/example/config/4 || bail "cannot restore crosspost link"
rm -f "$MAIL_LOG"
status=0
/bin/sh "$expirerm" remove.list >out 2>err || status=$?
ok "the repaired batch succeeds" test "$status" -eq 0
ok "retry removes the primary and remaining crosspost" \
    test ! -e spool/a/b/5 -a ! -e spool/example/config/4
ok "retry ignores the crosspost already removed" test ! -s err
ok "the successful batch is archived" cmp -s expected.list log/expire.list
ok "successful cancellation promotes the tombstones" \
    cmp -s expected.tokens db/expireover.tombstone
ok "the pending log has been renamed" test ! -e db/expireover.tombstone.NEW
ok "successful retry sends no failure mail" test ! -e "$MAIL_LOG"
