#! /bin/sh
# Check the handoff of delayed removal lists across news.daily runs.

. "${C_TAP_SOURCE:-.}/tap/libtap.sh"
plan 24

scripts=$(cd "${C_TAP_SOURCE:-.}/../scripts" && pwd) || bail "no scripts"
work=$(mktemp -d "${TMPDIR:-/tmp}/news-daily.XXXXXXXX") || bail "mktemp failed"
work=$(cd "$work" && pwd) || bail "no work directory"
trap 'rm -rf "$work"; finish' 0

daily() (
    export PATHETC="$PWD" PATHBIN="$PWD" PATHSPOOL="$PWD" LOCKS="$PWD"
    export HISTORY="$PWD/history" MOST_LOGS="$PWD" RNEWS=true SED=sed SORT=sort
    export GROUPBASEEXPIRY="$1" ENABLEOVERVIEW="$1"
    shlock() { echo "$$" >"$4"; }
    sleep() { :; }
    ctlinnd() { echo 'Server running'; }
    mv() {
        if [ "$1" = "$PWD/expire.rm" ]; then
            test -f LOCK.news.daily || touch unlocked
            test ! -f fail-move || return 1
        fi
        command mv "$@"
    }
    expire() {
        touch ran
        for flag; do
            case "$flag" in
            -z*)
                if [ -f no-removals ]; then
                    : >"${flag#-z}"
                else
                    echo current >"${flag#-z}"
                fi
                ;;
            esac
        done
    }
    expireover() { expire "$@"; }
    expirerm() {
        # A failed removal leaves the list for the administrator to retry.
        echo "$1" >>processed
        return 1
    }
    set -- nomail notdaily norenumber noprocbatch norm delayrm
    . "$scripts/news.daily.in" >daily.log 2>&1
)

for group in false true; do
    mkdir "$work/$group" && cd "$work/$group" || bail "cannot enter work dir"
    label="groupbaseexpiry=$group"
    echo interrupted >expire.rm
    echo previous >"expire.rm.$$"
    ok "$label: finish the next run" daily "$group"
    ok_program "$label: keep the previous failed list on PID reuse" \
        0 previous cat "expire.rm.$$"
    saved=$(grep -l '^interrupted$' expire.rm.*)
    ok "$label: preserve the interrupted list" test -n "$saved"
    ok "$label: report its location" grep -Fq "$PWD/$saved" daily.log
    ok_program "$label: retain the new list when expirerm fails" \
        0 current cat "$(cat processed)"
    ok "$label: move both lists under the lock" test ! -e unlocked

    echo leftover >expire.rm
    rm -f processed
    touch no-removals
    ok "$label: finish a run with no removals" daily "$group"
    ok "$label: leave the saved list for manual retry" test ! -e processed

    echo another >expire.rm
    rm -f ran no-removals
    touch fail-move
    daily "$group"
    ok "$label: stop on a failed move" test "$?" -eq 1
    ok_program "$label: leave the list in place" 0 another cat expire.rm
    ok "$label: skip expiry" test ! -f ran
    ok "$label: release the lock on error" test ! -e LOCK.news.daily
done
