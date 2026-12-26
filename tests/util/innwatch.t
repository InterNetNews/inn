#! /bin/sh
# Exercise the shell templates without starting a server or waiting for
# the normal innwatch and news.daily sleep intervals.

. "${C_TAP_SOURCE:-.}/tap/libtap.sh"
plan 8

scripts=$(cd "${C_TAP_SOURCE:-.}/../scripts" && pwd) || bail "no scripts"
work=$(mktemp -d "${TMPDIR:-/tmp}/innwatch.XXXXXXXX") || bail "mktemp failed"
work=$(cd "$work" && pwd) || bail "no work directory"
trap 'rm -rf "$work"; finish' 0
cd "$work" || bail "cannot enter work directory"

export LOCKS="$work" SPOOL="$work" MOST_LOGS="$work" AWK=awk SED=sed
export SERVERPID="$work/innd.pid" WATCHPID="$work/innwatch.pid"
export CTLWATCH="$work/innwatch.ctl"
shlock() { echo "$$" >"$4"; }

# Use the sample load rules and one disk rule.  Stop after three passes,
# allowing a failed go to be retried once.
cat >"$CTLWATCH" <<'EOF'
!end!*!wc -l < passes!gt!3!exit!
!load!load hiload!cat load!lt!1000!go!loadav
!hiload!+ load!cat load!gt!2000!throttle!loadav
!load!+!cat load!gt!1500!pause!loadav
!disk!!cat space!lt!25000!throttle!No space
EOF

# Change the server mode, load and PID after the first stop.  Record
# the actions taken by innwatch on the next two passes.
watch() (
    nextmode=$1
    nextload=$2
    nextpid=${3:-1}
    echo "${4:-1700}" >load
    set --
    echo 1 >"$SERVERPID"
    echo 10 >space
    : >passes
    mode=running
    sleep() { echo pass >>passes; }
    ctlinnd() {
        case "$*" in
        "-s "*mode) return 0 ;;
        *mode) echo "Server $mode" ;;
        "-s pause "* | "-s throttle "*)
            if [ -n "$nextmode" ]; then
                mode=$nextmode
                nextmode=''
                echo "$nextload" >load
                echo "$nextpid" >"$SERVERPID"
                if [ "$2" = throttle ]; then
                    echo 50000 >space
                fi
            else
                echo "$2 $3"
                mode="${2}d $3"
            fi
            ;;
        "-s go "*)
            echo "$2 $3"
            return 1
            ;;
        esac
    }
    . "$scripts/innwatch.in"
)

reason='loadav [innwatch:load] 1700 gt 1500'
ok_program "check disk space above the recovery threshold" 0 \
    'throttle No space [innwatch:disk] 10 lt 25000' watch running 1200
ok_program "pause again if load is still high" 0 "pause $reason" \
    watch running 1700
ok_program "restore the pause on a new server process" 0 "pause $reason" \
    watch running 1200 2
ok_program "keep the reason when retrying go" 0 "go $reason
go $reason" watch 'paused maintenance' 500

disk='No space [innwatch:disk] 10 lt 25000'
ok_program "retry automatic recovery with the same reason" 0 "go $disk
go $disk" watch 'throttled maintenance' 500 1 500

# news.daily must supply exactly the pause reason to throttle.
daily() (
    export PATHETC="$work" PATHBIN="$work" PATHSPOOL="$work"
    export HISTORY="$work/history" RNEWS=true ENABLEOVERVIEW=false
    mode="paused $reason"
    sleep() { :; }
    ctlinnd() {
        case "$*" in
        *mode) echo "Server $mode" ;;
        *throttle*)
            [ "$#" = 5 ] && [ "$5" = "$reason" ] || return 1
            mode="throttled $5"
            ;;
        esac
    }
    expire() { echo "$mode" >expired; }
    set -- nomail notdaily noexpireover norenumber noprocbatch norm
    . "$scripts/news.daily.in" >daily.log 2>&1
)
ok "news.daily preserves the pause reason" daily
ok_program "run expire while throttled" 0 "throttled $reason" cat expired
ok "news.daily released its lock" test ! -e LOCK.news.daily
