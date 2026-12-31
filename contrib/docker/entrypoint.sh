#!/bin/bash
##  Entry point of the INN image: prepares a site in /usr/local/news on the
##  first start (or on empty volumes) and runs ovsqlite-server and innd.
##
##  The host name of the container becomes pathhost, with ".invalid" appended
##  when it has no dot.
##
##  Environment (the first two are read on the first start of a container):
##    INN_READERS  hosts allowed to read and post (default: only the container
##                 itself)
##    INN_PEERS    hosts allowed to feed articles (default: none)
##    INN_GROUPS   newsgroups to create, separated by commas or spaces

set -eu

P=/usr/local/news
ETC=$P/etc

# Prepare empty mounts and start syslog before running INN as news.
if [ "$(id -u)" = 0 ]; then
    for d in spool spool/articles spool/overview spool/incoming \
        spool/incoming/bad spool/outgoing spool/archive spool/innfeed \
        log log/OLD run tmp db; do
        mkdir -p "$P/$d"
        chown news:news "$P/$d"
    done
    # Files that root has restored from a backup must be writable by news.
    find "$P/db" -maxdepth 1 -type f ! -user news -exec chown news:news {} +

    busybox syslogd -n -O - &
    logger=$!
    tries=50
    while [ ! -S /dev/log ]; do
        if [ "$tries" -eq 0 ] || ! kill -0 "$logger" 2>/dev/null; then
            echo "Cannot start syslogd" >&2
            exit 1
        fi
        sleep 0.1
        tries=$((tries - 1))
    done
    exec setpriv --reuid=news --regid=news --init-groups "$0"
fi

# set_conf KEY VALUE: set a parameter in inn.conf.
set_conf() {
    if grep -q "^$1:" "$ETC/inn.conf"; then
        sed -i "s|^$1:.*|$1: $2|" "$ETC/inn.conf"
    else
        printf '%s: %s\n' "$1" "$2" >>"$ETC/inn.conf"
    fi
}

if [ ! -e "$ETC/.docker-generated" ]; then
    host=$(hostname)
    case $host in
    *.*) ;;
    *) host=$host.invalid ;;
    esac
    set_conf pathhost "$host"
    set_conf domain "${host#*.}"

    cat >"$ETC/readers.conf" <<EOT
auth "all" {
    hosts: "${INN_READERS:-localhost, 127.0.0.1, ::1}"
    default: "<reader>"
}
access "all" {
    users: "<reader>"
    newsgroups: "*"
    access: RP
}
EOT
    : >"$ETC/incoming.conf"
    for peer in $(printf '%s' "${INN_PEERS:-}" | tr ',' ' '); do
        printf 'peer "%s" {\n    hostname: "%s"\n}\n' "$peer" "$peer" \
            >>"$ETC/incoming.conf"
    done
    printf 'ME:*::\n' >"$ETC/newsfeeds"
    touch "$ETC/.docker-generated"
fi

# Use the same paths and flags as rc.news, including a mounted inn.conf.
. "$P/lib/innshellvars"
mkdir -p "$SPOOL" "$OVERVIEWDIR"

# A replacement container has no pid file from the previous one.  Check
# the article numbers on its first start as well as after a crash.
renumber=
if [ ! -f "$PATHRUN/.docker-started" ] || [ -f "$SERVERPID" ] \
    || [ -f "$PATHRUN/.rebuildoverview" ]; then
    renumber=-r
fi

if [ ! -s "$ACTIVE" ]; then
    if [ -s "$NEWACTIVE" ]; then
        mv "$NEWACTIVE" "$ACTIVE"
        renumber=-r
    elif [ -s "$OLDACTIVE" ]; then
        cp "$OLDACTIVE" "$ACTIVE"
        renumber=-r
    else
        # Only seed a new site.  Never reset article numbers on a used spool.
        # A new file system may contain lost+found.
        existing=$(find "$PATHDB" "$SPOOL" "$OVERVIEWDIR" -mindepth 1 \
            -name lost+found -prune -o -print -quit)
        if [ -n "$existing" ] || [ -e "$HISTORY.sqlite" ] \
            || [ -e "$HISTORY" ]; then
            echo "Cannot recover $ACTIVE. Restore it from backup." >&2
            exit 1
        fi
        for g in control control.cancel junk; do
            printf '%s 0000000000 0000000001 n\n' "$g"
        done >"$ACTIVE"
        touch "$NEWSGROUPS" "$ACTIVETIMES"
    fi
fi
for g in $(printf '%s' "${INN_GROUPS:-}" | tr ',' ' '); do
    if ! awk -v g="$g" '$1 == g { found = 1 } END { exit !found }' \
        "$ACTIVE"; then
        printf '%s 0000000000 0000000001 y\n' "$g" >>"$ACTIVE"
        printf '%s\tGroup %s.\n' "$g" "$g" >>"$NEWSGROUPS"
        printf '%s %s %s\n' "$g" "$(date +%s)" "$NEWSMASTER" >>"$ACTIVETIMES"
    fi
done

# An empty bind mount hides the database created by make install.  Only
# initialize an empty site.  Rebuilding from articles loses remembered IDs.
if [ "$HISMETHOD" = hissqlite ] && [ ! -s "$HISTORY.sqlite" ]; then
    existing=$(find "$SPOOL" "$OVERVIEWDIR" -mindepth 1 \
        -name lost+found -prune -o -print -quit)
    if [ -n "$existing" ] || [ -s "$HISTORY" ]; then
        echo "Cannot recover $HISTORY.sqlite. Restore it from backup." >&2
        exit 1
    fi
    "$PATHBIN/makehistory"
fi

# No previous processes survive a container restart, but their PIDs can
# be reused.  Finish any removals left by news.daily delayrm.
rm -f "$LOCKS"/LOCK*
for list in "$MOST_LOGS"/expire.rm "$MOST_LOGS"/expire.rm.*; do
    if [ -f "$list" ] && [ -s "$list" ]; then
        if ! "$PATHBIN/expirerm" -r "$list"; then
            echo "Could not finish $list. Will retry on restart." >&2
        fi
    fi
done

rm -f "$SERVERPID" "$PATHRUN/.rebuildoverview"
touch "$PATHRUN/.docker-started"

# Split innflags into arguments without expanding file names.
read -r -a flags <<<"$renumber ${INNFLAGS:-}"
set -- "$INND" -f "${flags[@]}"
if [ "$OVMETHOD" != ovsqlite ] || [ "$ENABLEOVERVIEW" != true ]; then
    exec "$@"
fi

# Stop innd first so ovsqlite-server can commit the last overview writes.
stop_servers() {
    local status=$? pid
    trap '' TERM INT HUP
    for pid in "$innd_pid" "$overview_pid"; do
        if [ -n "$pid" ] && kill "$pid" 2>/dev/null; then
            wait "$pid" || status=$?
        fi
    done
    # Retry the article number check if startup or either server failed.
    if [ -z "$innd_pid" ] || [ "$status" -ne 0 ]; then
        rm -f "$PATHRUN/.docker-started"
    fi
    exit "$status"
}

innd_pid=
"$PATHBIN/ovsqlite-server" -d &
overview_pid=$!
trap stop_servers EXIT
trap 'exit 0' TERM INT HUP

# A stale socket can survive a restart.  Open a writer connection without
# sending any articles to check that the server is accepting requests.
deadline=$((SECONDS + 60))
until timeout 1 "$PATHBIN/overchan" /dev/null >/dev/null 2>&1; do
    if ! kill -0 "$overview_pid" 2>/dev/null; then
        echo "Cannot start ovsqlite-server" >&2
        exit 1
    fi
    if [ "$SECONDS" -ge "$deadline" ]; then
        echo "Timed out waiting for ovsqlite-server" >&2
        # Give the server time to close the database if it is still opening.
        kill -TERM "$overview_pid" 2>/dev/null || exit 1
        for ((i = 0; i < 5; i++)); do
            sleep 1
            kill -0 "$overview_pid" 2>/dev/null || exit 1
        done
        kill -KILL "$overview_pid" 2>/dev/null || :
        wait "$overview_pid" 2>/dev/null || :
        exit 1
    fi
    sleep 0.1
done

"$@" &
innd_pid=$!
failure=
wait -n -p stopped "$innd_pid" "$overview_pid" || failure=$?
if [ "${stopped:-}" = "$overview_pid" ]; then
    echo "ovsqlite-server exited while innd was running" >&2
    exit "${failure:-1}"
elif [ -n "$failure" ]; then
    exit "$failure"
fi
