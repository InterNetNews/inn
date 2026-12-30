#! /bin/sh
# Retain overview for later expiry after removal-list errors or a partial
# crosspost to a group with a longer retention period.

. "${C_TAP_SOURCE:-.}/tap/libtap.sh"
plan 284

root=$(cd "${C_TAP_BUILD:-.}/.." && pwd) || bail "cannot find build tree"
data=$(cd "${C_TAP_SOURCE:-.}/data" && pwd) || bail "cannot find test data"
work=$(mktemp -d "${TMPDIR:-/tmp}/delayrm-retry.XXXXXXXX") \
    || bail "mktemp failed"
work=$(cd "$work" && pwd) || bail "cannot find temporary directory"
helper="$root/tests/expire/delayrm-test"
expirerm="$data/../../expire/expirerm.in"
server_pid=
cleanup() {
    if [ -n "$server_pid" ]; then
        kill "$server_pid" 2>/dev/null
        wait "$server_pid" 2>/dev/null
        server_pid=
    fi
}
trap 'cleanup; rm -rf "$work"; finish' 0
user=$(id -un) || bail "cannot determine user"
group=$(id -gn) || bail "cannot determine group"
PATH="$root/expire:$PATH"
MAILCMD="$work/mail"
cat >"$MAILCMD" <<'EOF'
#!/bin/sh
cat >/dev/null
EOF
chmod +x "$MAILCMD" || bail "cannot prepare mail stub"
NEWSMASTER=test.invalid
export PATH MAILCMD NEWSMASTER

# A failed open or a timeout cannot establish that a record is absent.
# Also reject lookup warnings, since OVgetartinfo returns false on errors.
check_record() {
    result=$("$helper" lookup "$2" "$3" 2>&1)
    rc=$?
    if [ "$rc" -eq 0 ] && [ "$result" = "$1" ]; then
        return 0
    fi
    diag "$name: expected $2:$3 $1, lookup exited with status $rc"
    printf '%s\n' "$result" | sed 's/^/# /'
    return 1
}
remaining() {
    if [ "$mode" = purge ]; then
        test -f spool/example/later/1
        return
    fi
    test -f spool/example/config/1 && test -f spool/example/config/2 \
        && test -f spool/example/later/1
}
expired() {
    check_record absent example.config 1 \
        && check_record absent example.config 2 \
        && check_record absent example.later 1
}
removed() {
    test ! -e spool/example/config/1 && test ! -e spool/example/config/2 \
        && test ! -e spool/example/later/1
}

# Expire partial crossposts and a complete control.
# Reverse the Xref order for delayed removal, so the missing overview
# record belongs to the primary spool path.
check_crossposts() {
    printf '%s\n' 'example.test 3 1 y' 'example.config 11 1 y' \
        'example.later 1 1 y' >db/active
    printf '%s\n' '*:A:0:0:0' 'example.config:A:0:10:10' >etc/expire.ctl
    set -- "$limit"
    for number in 1 2 3; do
        short="example.test:$number"
        long=$((number + 9))
        xref="$short example.config:$long"
        if [ "$number" = 3 ]; then
            # OVadd skips zero and a number starting with a sign.  Only
            # example.test can schedule removal, even with -e.
            xref="example.config:0 example.later:+1 $short"
        elif [ "$mode" != inline ]; then
            # The article number in overview has no leading zeroes.
            xref="example.config:0$long $short"
        fi
        sed -e 's/^Newsgroups:.*/Newsgroups: example.test,example.config/' \
            -e "s/^Xref:.*/Xref: host $xref/" "$data/articles/1" >article
        token=$("$root/frontends/sm" -s <article) || bail "cannot store $xref"
        set -- "$@" "$token" "$xref"
    done
    "$helper" setup-crossposts "$@" || bail "cannot prepare crossposts"
    set -- "${PERL:-perl}" -e 'alarm 30; exec @ARGV or die "exec: $!\n"' \
        "$root/expire/expireover" -s -q
    if [ "$mode" = earliest ]; then
        # Only one group per article should schedule removal with -e.
        ok "$name: expire both groups" "$@" -e -w 20 -z remove.list
        printf '%s\n' example/config/0 example/config/10 example/config/11 \
            example/test/1 example/test/2 example/test/3 >expected.list
        LC_ALL=C sort remove.list >actual.list || bail "cannot sort paths"
        ok "$name: schedule each path once" cmp -s expected.list actual.list
        ok "$name: process removal list" /bin/sh "$expirerm" remove.list
        ok "$name: primary path removed" test ! -e spool/example/config/10
        ok "$name: skipped entries do not prevent removal" \
            test ! -e spool/example/test/3
        return
    fi
    if [ "$mode" = delayed ]; then
        set -- "$@" -z remove.list
    fi
    ok "$name: first expiry pass" "$@"
    if [ "$limit" -eq 0 ]; then
        ok "$name: complete crosspost expires in the first group" \
            check_record absent example.test 1
        ok "$name: complete crosspost remains in the other group" \
            check_record present example.config 10
    else
        ok "$name: partial crosspost retains its only record" \
            check_record present example.test 1
        ok "$name: oversized record is absent" \
            check_record absent example.config 10
    fi
    ok "$name: complete crosspost expires in the first group" \
        check_record absent example.test 2
    ok "$name: complete crosspost remains in the other group" \
        check_record present example.config 11
    ok "$name: retain the only record after skipping invalid numbers" \
        check_record present example.test 3
    if [ "$mode" = delayed ]; then
        ok "$name: no premature removal" test ! -s remove.list
    fi
    ok "$name: first spool path survives" test -f spool/example/test/1
    ok "$name: second spool path survives" test -f spool/example/config/10
    ok "$name: second expiry pass" "$@" -w 20
    if [ "$mode" = delayed ]; then
        ok "$name: process removal list" /bin/sh "$expirerm" remove.list
    fi
    ok "$name: retained record expires" check_record absent example.test 1
    ok "$name: first spool path removed" test ! -e spool/example/test/1
    ok "$name: second spool path removed" test ! -e spool/example/config/10
    ok "$name: skipped entries do not prevent removal" \
        test ! -e spool/example/test/3
}

# Older overchan versions accept numbers with a leading plus sign.  When
# every entry has a sign, -e must fall back to the first group and schedule
# once.
check_fallback() {
    printf '%s\n' 'example.test 1 1 y' 'example.config 10 1 y' >db/active
    for overview_group in example.test example.config; do
        "$root/storage/tradindexed/tdx-util" -c -n "$overview_group" \
            || bail "cannot create $overview_group"
    done
    sed -e 's/^Newsgroups:.*/Newsgroups: example.test,example.config/' \
        -e 's/example.test:1$/example.test:1 example.config:10/' \
        "$data/articles/1" >article
    token=$("$root/frontends/sm" -s <article) || bail "cannot store crosspost"
    # Keep the real article unchanged.  Its token resolves both spool paths
    # when the malformed primary overview entry schedules cancellation.
    "$helper" setup-legacy "$token" || bail "cannot prepare signed entries"
    ok "$name: first signed entry was stored" \
        check_record present example.test 1
    ok "$name: second signed entry was stored" \
        check_record present example.config 10
    ok "$name: expire signed entries" "${PERL:-perl}" \
        -e 'alarm 30; exec @ARGV or die "exec: $!\n"' \
        "$root/expire/expireover" -e -s -q -z remove.list
    printf '%s\n' "$token" >expected.list
    ok "$name: schedule cancellation once" cmp -s expected.list remove.list
    ok "$name: first overview entry expired" \
        check_record absent example.test 1
    ok "$name: second overview entry expired" \
        check_record absent example.config 10
    ok "$name: process removal list" /bin/sh "$expirerm" remove.list
    ok "$name: first spool path removed" test ! -e spool/example/test/1
    ok "$name: second spool path removed" test ! -e spool/example/config/10
}

for method in tradindexed buffindexed ovsqlite ovdb ovdb-nocompact; do
    case "$method" in
    ovsqlite) feature=HAVE_SQLITE3 ;;
    ovdb*) feature=HAVE_BDB ;;
    *) feature= ;;
    esac
    if [ -n "$feature" ] \
        && ! grep -q "^#define $feature " "$root/include/config.h"; then
        skip_block 32 "$method support not compiled"
        if [ "$method" = ovsqlite ]; then
            skip_block 33 "$method support not compiled"
        fi
        continue
    fi
    modes='early late'
    case "$method" in
    tradindexed)
        limit=0
        modes="$modes inline delayed earliest fallback"
        ;;
    buffindexed)
        limit=8192
        modes="$modes purge inline delayed earliest"
        ;;
    ovsqlite)
        limit=100000
        modes="$modes inline delayed earliest"
        ;;
    esac
    for mode in $modes; do
        name="$method/$mode"
        mkdir -p "$work/$name" || bail "cannot create $name"
        cd "$work/$name" || bail "cannot enter $name"
        mkdir db etc spool ov-tmp logs run || bail "cannot create directories"
        cp "$data/etc/storage.conf" etc/storage.conf \
            || bail "cannot copy storage.conf"
        INNCONF="$work/$name/etc/inn.conf"
        # Absolute configuration and article paths also let fastrm cancel
        # a storage token after expirerm changes to the spool directory.
        sed -e "s/^ovmethod:.*/ovmethod: ${method%-nocompact}/" \
            -e "s|^pathnews:.*|pathnews: \"$work/$name\"|" \
            -e "s|^patharticles:.*|patharticles: \"$work/$name/spool\"|" \
            "$data/etc/inn-tdx.conf" >"$INNCONF" \
            || bail "cannot create inn.conf"
        # Relative pathrun keeps Unix socket names short even with a long
        # TMPDIR.  All clients and the foreground server use this directory.
        # Cache only our three groups to avoid a warning on low fd limits.
        cat >>"$INNCONF" <<EOF
runasuser: "$user"
runasgroup: "$group"
pathrun: run
overcachesize: 3
groupbaseexpiry: true
expiretombstone: true
EOF
        SPOOL="$work/$name/spool"
        PATHDB="$work/$name/db"
        MOST_LOGS="$work/$name/logs"
        export INNCONF SPOOL PATHDB MOST_LOGS
        printf '%s\n' 'example.test 1 1 y' 'example.config 2 1 y' >db/active
        if [ "$mode" != purge ]; then
            echo 'example.later 1 1 y' >>db/active
        fi
        echo '*:A:0:0:0' >etc/expire.ctl
        case "$method" in
        buffindexed)
            cp "$data/etc/buffindexed.conf" etc/buffindexed.conf
            dd if=/dev/zero of=ov-tmp/buffer bs=1024 count=1024 2>/dev/null \
                || bail "cannot create buffindexed buffer"
            ;;
        ovdb*)
            # No concurrent writers or lock cycles require a real monitor.
            touch run/ovdb.sem
            echo $$ >run/ovdb_monitor.pid
            printf '%s\n' 'numdbfiles 2' 'readserver false' >etc/ovdb.conf
            if [ "$method" = ovdb-nocompact ]; then
                echo 'nocompact 1' >>etc/ovdb.conf
            else
                echo 'nocompact 0' >>etc/ovdb.conf
            fi
            ;;
        ovsqlite)
            "${PERL:-perl}" -e 'alarm 60; exec @ARGV or die "exec: $!\n"' \
                "$root/storage/ovsqlite/ovsqlite-server" -d \
                >server.log 2>&1 &
            server_pid=$!
            waited=0
            while [ ! -S run/ovsqlite.sock ] && [ ! -s run/ovsqlite.port ]; do
                if ! kill -0 "$server_pid" 2>/dev/null \
                    || [ "$waited" -ge 50 ]; then
                    cat server.log >&2
                    bail "ovsqlite-server did not start"
                fi
                sleep 0.1
                waited=$((waited + 1))
            done
            ;;
        esac
        case "$mode" in
        inline | delayed | earliest)
            check_crossposts
            cleanup
            continue
            ;;
        fallback)
            check_fallback
            cleanup
            continue
            ;;
        esac
        set --
        for entry in example.test:1 example.config:1 example.config:2 \
            example.later:1; do
            sed "s/example.test:1/$entry/" "$data/articles/1" >article
            token=$("$root/frontends/sm" -s <article) \
                || bail "cannot store $entry"
            set -- "$@" "$token"
        done
        setup=setup
        if [ "$mode" = purge ]; then
            setup='setup-purge'
        fi
        "$helper" "$setup" "$@" || bail "cannot prepare overview"
        if [ "$mode" = purge ]; then
            # The purge only takes groups older than the run, in seconds.
            sleep 2
        fi

        status=0
        INN_TEST_DELAYRM="$mode" "$helper" -s -q -z remove.list \
            >log 2>&1 || status=$?
        ok "$name: output failure is reported" test "$status" -eq 1
        echo example/test/1 >expected.list
        if [ "$mode" = purge ]; then
            printf '%s\n' example/config/1 example/config/2 >>expected.list
        fi
        ok "$name: earlier batch reached the list" \
            cmp -s expected.list remove.list
        ok "$name: no read-only cancellation fallback" \
            test "$(grep -c 'read only storage api' log)" -eq 0
        ok "$name: earlier batch expired" \
            check_record absent example.test 1
        if [ "$mode" = purge ]; then
            ok "$name: active group's first record expired" \
                check_record absent example.config 1
            ok "$name: active group's second record expired" \
                check_record absent example.config 2
        else
            ok "$name: failed batch retains its first record" \
                check_record present example.config 1
            ok "$name: failed batch retains its second record" \
                check_record present example.config 2
        fi
        ok "$name: later group is not purged" \
            check_record present example.later 1
        ok "$name: pending tombstones are discarded" \
            test ! -e db/expireover.tombstone.NEW
        ok "$name: partial list can be processed" \
            /bin/sh "$expirerm" remove.list
        ok "$name: unscheduled articles remain" remaining

        ok "$name: expiry can be retried" env INN_TEST_DELAYRM=normal \
            "$helper" -s -q -z retry.list
        if [ "$mode" = purge ]; then
            echo "$4" >expected.list
        else
            printf '%s\n' example/config/1 example/config/2 example/later/1 \
                >expected.list
        fi
        ok "$name: retry schedules the remaining articles" \
            cmp -s expected.list retry.list
        ok "$name: retry removes their overview" expired
        ok "$name: retry list can be processed" \
            /bin/sh "$expirerm" retry.list
        ok "$name: retry removes the article files" removed
        ok "$name: retry allows tombstone promotion" \
            test -f db/expireover.tombstone
        cleanup
    done
done
