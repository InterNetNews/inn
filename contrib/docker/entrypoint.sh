#!/bin/sh
##  Entry point of the INN image: prepares a site in /usr/local/news on the
##  first start (or on empty volumes) and runs innd in the foreground.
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
    set_conf ovmethod tradindexed
    set_conf hismethod hisv6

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
    for peer in $(echo "${INN_PEERS:-}" | tr ',' ' '); do
        printf 'peer "%s" {\n    hostname: "%s"\n}\n' "$peer" "$peer" \
            >>"$ETC/incoming.conf"
    done
    printf 'ME:*::\n' >"$ETC/newsfeeds"
    touch "$ETC/.docker-generated"
fi

# Empty volumes: the spool directories and the database.
for d in spool spool/articles spool/overview spool/incoming spool/incoming/bad \
    spool/outgoing spool/archive spool/innfeed log log/OLD run tmp db; do
    mkdir -p "$P/$d"
    chown news:news "$P/$d"
done
if [ ! -s "$P/db/active" ]; then
    for g in control control.cancel junk; do
        printf '%s 0000000000 0000000001 n\n' "$g"
    done >"$P/db/active"
    : >"$P/db/newsgroups"
    : >"$P/db/active.times"
fi
for g in $(echo "${INN_GROUPS:-}" | tr ',' ' '); do
    if ! awk -v g="$g" '$1 == g { found = 1 } END { exit !found }' \
        "$P/db/active"; then
        printf '%s 0000000000 0000000001 y\n' "$g" >>"$P/db/active"
        printf '%s\tGroup %s.\n' "$g" "$g" >>"$P/db/newsgroups"
    fi
done
chown news:news "$P/db/active" "$P/db/newsgroups" "$P/db/active.times"
if [ ! -e "$P/db/history" ]; then
    su news -s /bin/sh -c "cd $P/db && touch history && $P/bin/makedbz -i -o"
fi

# INN logs to syslog.  Send the messages to the output of the container.
busybox syslogd -n -O - &

# Like rc.news, renumber the active file after an unclean stop, which leaves
# the pid file.
renumber=
if [ -e "$P/run/innd.pid" ]; then
    renumber=-r
    rm -f "$P/run/innd.pid"
fi

exec "$P/bin/innd" -f $renumber
