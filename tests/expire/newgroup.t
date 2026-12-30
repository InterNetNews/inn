#! /bin/sh
# New groups must survive the purge even if absent from the active snapshot.

. "${C_TAP_SOURCE:-.}/tap/libtap.sh"
plan 64

root=$(cd "${C_TAP_BUILD:-.}/.." && pwd) || bail "cannot find build tree"
data=$(cd "${C_TAP_SOURCE:-.}/data" && pwd) || bail "cannot find test data"
work=$(mktemp -d "${TMPDIR:-/tmp}/expire-newgroup.XXXXXXXX") \
    || bail "mktemp failed"
work=$(cd "$work" && pwd) || bail "cannot find temporary directory"
helper="$root/tests/expire/newgroup-test"
user=$(id -un) || bail "cannot determine user"
group=$(id -gn) || bail "cannot determine group"
server_pid=
cleanup() {
    if [ -n "$server_pid" ]; then
        kill "$server_pid" 2>/dev/null
        wait "$server_pid" 2>/dev/null
        server_pid=
    fi
}
trap 'cleanup; rm -rf "$work"; finish' 0

check_group() {
    result=$("$helper" check "$1" 2>&1)
    rc=$?
    if [ "$rc" -eq 0 ] && [ "$result" = "$2" ]; then
        return 0
    fi
    diag "$name: $1 lookup exited with status $rc"
    printf '%s\n' "$result" | sed 's/^/# /'
    return 1
}

for method in tradindexed buffindexed ovsqlite ovdb; do
    case "$method" in
    ovsqlite) feature=HAVE_SQLITE3 ;;
    ovdb) feature=HAVE_BDB ;;
    *) feature= ;;
    esac
    if [ -n "$feature" ] \
        && ! grep -q "^#define $feature " "$root/include/config.h"; then
        skip_block 16 "$method support not compiled"
        continue
    fi
    for phase in open walk; do
        name="$method/$phase"
        mkdir -p "$work/$name" || bail "cannot create $name"
        cd "$work/$name" || bail "cannot enter $name"
        mkdir db etc spool ov-tmp logs run || bail "cannot create directories"
        cp "$data/etc/storage.conf" etc/storage.conf \
            || bail "cannot copy storage.conf"
        INNCONF="$work/$name/etc/inn.conf"
        sed -e "s/^ovmethod:.*/ovmethod: $method/" \
            -e "s|^pathnews:.*|pathnews: \"$work/$name\"|" \
            -e "s|^patharticles:.*|patharticles: \"$work/$name/spool\"|" \
            "$data/etc/inn-tdx.conf" >"$INNCONF" \
            || bail "cannot create inn.conf"
        # Exercise both expiration settings.  Relative pathrun keeps Unix
        # socket names short even with a long TMPDIR.
        groupbase=false
        if [ "$phase" = walk ]; then
            groupbase=true
        fi
        cat >>"$INNCONF" <<EOF
runasuser: "$user"
runasgroup: "$group"
pathrun: run
overcachesize: 3
groupbaseexpiry: $groupbase
expiretombstone: false
EOF
        export INNCONF
        echo 'example.processed 0 1 y' >db/active
        echo '*:A:never:never:never' >etc/expire.ctl
        case "$method" in
        buffindexed)
            cp "$data/etc/buffindexed.conf" etc/buffindexed.conf
            dd if=/dev/zero of=ov-tmp/buffer bs=1024 count=1024 2>/dev/null \
                || bail "cannot create buffindexed buffer"
            ;;
        ovdb)
            touch run/ovdb.sem
            echo $$ >run/ovdb_monitor.pid
            printf '%s\n' 'numdbfiles 2' 'readserver false' >etc/ovdb.conf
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
        for entry in forgotten created; do
            sed "s/example.test:1/example.$entry:1/" "$data/articles/1" \
                >article
            token=$("$root/frontends/sm" -s <article) \
                || bail "cannot store $entry"
            if [ "$entry" = forgotten ]; then
                old_token=$token
            fi
        done
        "$helper" setup "$old_token" "$token" || bail "cannot prepare overview"
        INN_TEST_NEWGROUP_TOKEN=$token
        export INN_TEST_NEWGROUP_TOKEN
        # A forgotten group must predate the expiration cutoff in seconds.
        sleep 2

        status=0
        INN_TEST_NEWGROUP=walk "$helper" -q -f missing >log 2>&1 || status=$?
        ok "$name: invalid input fails" test "$status" -eq 1
        ok "$name: error names the input" \
            grep -q "can't read active file (missing)" log
        ok "$name: invalid input fails before the history walk" \
            test ! -e created

        status=0
        INN_TEST_NEWGROUP=$phase "$helper" -q >log 2>&1 || status=$?
        if [ "$status" -ne 0 ]; then
            sed 's/^/# /' log
        fi
        ok "$name: expiration succeeds" test "$status" -eq 0
        ok "$name: group created at the injection point" test -f created
        ok "$name: new group and its record survive" \
            check_group example.created "$(printf 'count=1\n%s' "$token")"
        # tradindexed does not purge omitted groups, and buffindexed only
        # does so with groupbaseexpiry.  Preserve those existing behaviors.
        expected=absent
        case "$method/$groupbase" in
        tradindexed/* | buffindexed/false)
            expected=$(printf 'count=1\n%s' "$old_token")
            ;;
        buffindexed/true)
            expected='count=0'
            ;;
        esac
        ok "$name: old deleted group handled normally" \
            check_group example.forgotten "$expected"
        ok "$name: active group remains" \
            check_group example.processed 'count=0'
        cleanup
    done
done
