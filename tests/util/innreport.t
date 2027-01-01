#! /bin/sh
#
# Test suite for innreport.
#
# Runs innreport from the source tree on a synthetic log file and compares
# its text report with the expected output.  The script is run directly,
# without fixscript, so the test does not depend on an installed INN::Config
# and innconfval; the two INN::Config variables innreport uses are set here.

count=1
printcount() {
    echo "$1 $count $2"
    count=$(expr $count + 1)
}

# runtests preserves its caller's working directory.  Normalize to the test
# build directory so that the relative paths in the test configuration work.
test_root=${C_TAP_BUILD:-}
if [ -z "$test_root" ]; then
    test_root=$(dirname "$0")
    test_root=$(cd "$test_root/.." && pwd)
fi
if ! cd "$test_root"; then
    echo "Bail out! cannot change to test directory $test_root"
    exit 1
fi

scripts="${C_TAP_SOURCE:-.}/../scripts"
innreport="$scripts/innreport.in"
data="data/innreport"
perl=${PERL:-perl}
if [ ! -r "$innreport" ] || [ ! -r "$data/news.notice" ]; then
    echo "Bail out! cannot find innreport or its test data"
    exit 1
fi

# Time::Piece is required by innreport but is absent from some Perl installs.
# Use a separate status so a broken interpreter still fails the test.
"$perl" -e 'exit(eval { require Time::Piece } ? 0 : 77)'
case $? in
0) ;;
77)
    echo "1..0 # skip Time::Piece required for innreport"
    exit 0
    ;;
*)
    echo "Bail out! cannot run $perl"
    exit 1
    ;;
esac

config=$(mktemp "${TMPDIR:-/tmp}/innreport-config.XXXXXXXX") || exit 1
trap 'rm -f "$config"' 0
awk -v scripts="$scripts" \
    '/^ *libpath / { print "    libpath \"" scripts "\";"; next } { print }' \
    "$data/innreport.conf" >"$config" || exit 1

run_innreport() {
    "$perl" -e '
        $INN::Config::version = "INN test suite";
        $INN::Config::pathhttp = ".";
        my $script = shift;
        do $script;
        die $@ if $@;
    ' "$innreport" -f "$config" -notdaily "$1"
}

echo 1..65

# Generate a session large enough to exercise the walker bitmap instead of
# storing a thousand group lines in the fixture.
# The client first fails to authenticate, so that adjust() removes it from
# the readership statistics, which must not affect the walker section.
log="innreport.log"
make_walker_log() {
    cat "$data/news.notice"
    awk 'BEGIN {
        host = "crawler.example.net"
        prefix = "Dec  6 03:%02d:%02d news nnrpd[110]: " host
        printf prefix " (192.0.2.60) connect - port 119\n", 40, 0
        printf prefix " bad_auth\n", 40, 0
        for (i = 1; i <= 1000; i++)
            printf prefix " group local.walk.g%d 0\n", 40 + int(i / 60), i % 60, i
        printf prefix " exit articles 5 groups 1000\n", 57, 0
        printf prefix " times user 1.000 system 0.500 idle 0.000 elapsed 960.000\n", 57, 0
    }'
}
make_walker_log >"$log"

# Run innreport and keep its output, then compare it with the expected one.
output="innreport.output"
if run_innreport "$log" >"$output" 2>&1; then
    printcount "ok"
else
    printcount "not ok"
fi
if diff "$data/news.notice.ok" "$output"; then
    printcount "ok"
else
    printcount "not ok"
fi

# A log can start in the middle of a reader session.  Its TLS negotiation
# and article count still belong to the report, even without a connect line.
cat >"$log" <<'EOF'
Dec  6 03:00:00 news innd: SERVER cancelled +id
Dec  6 03:00:01 news nnrpd[120]: starttls: TLSv1.3 with cipher TLS_AES_128_GCM_SHA256 (128/128 bits) no authentication
Dec  6 03:00:02 news nnrpd[120]: reader.example.org exit articles 3 groups 1
EOF
if run_innreport "$log" >"$output" 2>&1; then
    printcount "ok" "- report without connection starts"
else
    printcount "not ok" "- report without connection starts"
    cat "$output"
fi
if awk '
    $1 == "reader.example.org" && $2 == 0 && $3 == 3 { reader = 1 }
    $1 == "*.example.org" && $2 == 0 && $3 == 3 { domain = 1 }
    END { exit !(reader && domain) }
' "$output"; then
    printcount "ok" "- readership without a connection start"
else
    printcount "not ok" "- readership without a connection start"
fi
if awk '
    /^NNRP TLS sessions / { tls = 1 }
    tls && $1 == "TLSv1.3" && $2 == "TLS_AES_128_GCM_SHA256" {
        session = ($3 == 128 && $4 == 1 && $5 == "-")
    }
    tls && $1 == "TOTAL:" {
        total = ($2 == 1 && $3 == "-" && $4 == 1 && $5 == "-")
        tls = 0
    }
    END { exit !(session && total) }
' "$output"; then
    printcount "ok" "- TLS ratio without connection starts"
else
    printcount "not ok" "- TLS ratio without connection starts"
fi

# Pruning a separate denied client must not discard this reader's activity
# from the domain totals.
cat >>"$log" <<'EOF'
Dec  6 03:00:02 news nnrpd[120]: reader.example.org artstats get 3 time 2 size 4096
Dec  6 03:00:02 news nnrpd[120]: reader.example.org times user 0.001 system 0.001 idle 0.000 elapsed 60.000
Dec  6 03:00:03 news nnrpd[121]: denied.example.org (192.0.2.121) connect - port 119
Dec  6 03:00:03 news nnrpd[121]: denied.example.org no_permission
EOF
if run_innreport "$log" >"$output" 2>&1 && awk '
    $1 == "*.example.org" && $2 == 0 && $3 == 3 &&
        $4 == 4.0 && $5 == "KB" && $9 == "00:01:00" { domain = 1 }
    END { exit !domain }
' "$output"; then
    printcount "ok" "- domain activity survives pruning another client"
else
    printcount "not ok" "- domain activity survives pruning another client"
    cat "$output"
fi

# Only denied sessions are pruned from the readership of a host.  Two
# bad_auth lines in one session count as one denied connection and must not
# remove the articles another session of the same host read.
cat >"$log" <<'EOF'
Dec  6 03:00:00 news innd: SERVER cancelled +id
Dec  6 03:00:01 news nnrpd[11]: reader.example.org (192.0.2.2) connect - port 119
Dec  6 03:01:00 news nnrpd[11]: reader.example.org group alt.test 3
Dec  6 03:01:01 news nnrpd[11]: reader.example.org exit articles 3 groups 1
Dec  6 03:01:02 news nnrpd[11]: reader.example.org times user 0.001 system 0.001 idle 0.0 elapsed 63.0
Dec  6 03:01:03 news nnrpd[12]: reader.example.org (192.0.2.2) connect - port 119
Dec  6 03:01:04 news nnrpd[12]: reader.example.org bad_auth
Dec  6 03:01:05 news nnrpd[12]: reader.example.org bad_auth
EOF
if run_innreport "$log" >"$output" 2>&1; then
    printcount "ok" "- report with a denied session of a reading host"
else
    printcount "not ok" "- report with a denied session of a reading host"
    cat "$output"
fi
if awk '
    $1 == "reader.example.org" && $2 == 1 && $3 == 3 { reader = 1 }
    $1 == "*.example.org" && $2 == 1 && $3 == 3 { domain = 1 }
    END { exit !(reader && domain) }
' "$output"; then
    printcount "ok" "- repeated bad_auth denies one session"
else
    printcount "not ok" "- repeated bad_auth denies one session"
    cat "$output"
fi

# The same with the reading session started before the log: the only
# connection start of the host in the log is denied, but the articles of the
# other session are still reported.  Pruning denied clients of the same
# domain must not remove them from the domain totals.  adjust() removes the
# domain only when it prunes a client after the domain's connection count
# has reached zero, and Perl's hash order decides which client comes last;
# with 19 denied clients, an error shows in about 95% of the runs.
cat >"$log" <<'EOF'
Dec  6 03:00:00 news innd: SERVER cancelled +id
Dec  6 03:01:00 news nnrpd[11]: reader.example.org group alt.test 3
Dec  6 03:01:01 news nnrpd[11]: reader.example.org exit articles 3 groups 1
Dec  6 03:01:02 news nnrpd[11]: reader.example.org times user 0.001 system 0.001 idle 0.0 elapsed 63.0
Dec  6 03:01:03 news nnrpd[12]: reader.example.org (192.0.2.2) connect - port 119
Dec  6 03:01:04 news nnrpd[12]: reader.example.org no_permission
Dec  6 03:01:04 news nnrpd[12]: reader.example.org times user 0.001 system 0.001 idle 0.0 elapsed 1.0
EOF
i=1
while [ $i -le 19 ]; do
    prefix="Dec  6 03:01:05 news nnrpd[$((100 + i))]: denied$i.example.org"
    echo "$prefix (192.0.2.$((100 + i))) connect - port 119"
    echo "$prefix no_permission"
    echo "$prefix times user 0.001 system 0.001 idle 0.0 elapsed 1.0"
    i=$((i + 1))
done >>"$log"
if run_innreport "$log" >"$output" 2>&1; then
    printcount "ok" "- report with a denied session after the log start"
else
    printcount "not ok" "- report with a denied session after the log start"
    cat "$output"
fi
if awk '
    $1 == "reader.example.org" && $2 == 0 && $3 == 3 { reader = 1 }
    $1 == "*.example.org" && $2 == 0 && $3 == 3 { domain = 1 }
    END { exit !(reader && domain) }
' "$output"; then
    printcount "ok" "- denied session keeps an earlier session's articles"
else
    printcount "not ok" "- denied session keeps an earlier session's articles"
    cat "$output"
fi

# The log record of a failed AUTHINFO GENERIC login contains the command
# arguments, which may hold words such as "post ok" or "post failed" and
# a host name.  They must not be mistaken for the start of a post, ihave or
# noperm message: each record is an authentication failure of the host that
# logged it, and the host name in the arguments gets no rejected post.
cat >"$log" <<'EOF'
Dec  6 03:00:00 news nnrpd[130]: reader.example.org (192.0.2.130) connect - port 119
Dec  6 03:00:01 news nnrpd[130]: reader.example.org bad_auth
Dec  6 03:00:02 news nnrpd[130]: reader.example.org bad_auth <none> (AUTHINFO GENERIC check post ok)
Dec  6 03:00:03 news nnrpd[130]: reader.example.org bad_auth <none> (AUTHINFO GENERIC x other.example.net post failed y)
Dec  6 03:00:04 news nnrpd[130]: reader.example.org bad_auth <none> (AUTHINFO GENERIC x other.example.net ihave failed y)
Dec  6 03:00:04 news nnrpd[130]: reader.example.org bad_auth <none> (AUTHINFO GENERIC x other.example.net noperm post without permission)
Dec  6 03:00:05 news nnrpd[130]: reader.example.org times user 0.001 system 0.001 idle 0.000 elapsed 5.000
Dec  6 03:00:06 news nnrpd[131]: other.example.net (192.0.2.131) connect - port 119
Dec  6 03:00:07 news nnrpd[131]: other.example.net exit articles 1 groups 1
Dec  6 03:00:08 news nnrpd[131]: other.example.net times user 0.001 system 0.001 idle 0.000 elapsed 2.000
EOF
if run_innreport "$log" >"$output" 2>&1; then
    printcount "ok" "- report with generic login arguments"
else
    printcount "not ok" "- report with generic login arguments"
    cat "$output"
fi
if awk '
    /^NNRP authentication failures / { section = 1; next }
    /^$/ { section = 0 }
    section && $1 == "reader.example.org" && $2 == 5 { found = 1 }
    END { exit !found }
' "$output"; then
    printcount "ok" "- failed generic logins counted as failures"
else
    printcount "not ok" "- failed generic logins counted as failures"
    cat "$output"
fi
if awk '
    /^NNRP readership statistics / { section = 1; next }
    /^$/ { section = 0 }
    section && $1 == "other.example.net" { found = 1; ok = ($7 == 0 && $8 == 0) }
    END { exit !(found && ok) }
' "$output"; then
    printcount "ok" "- host in generic login arguments not credited"
else
    printcount "not ok" "- host in generic login arguments not credited"
    cat "$output"
fi

# A single-label host name has no domain suffix.  Collecting and adjusting
# must agree on the name of its domain, whatever pattern matched earlier.
cat >"$log" <<'EOF'
Dec  6 03:00:00 news innd: SERVER cancelled +id
Dec  6 03:00:02 news nnrpd[120]: localhost exit articles 3 groups 1
EOF
if run_innreport "$log" >"$output" 2>&1 && awk '
    $1 == "?" && $2 == 0 && $3 == 3 { domain = 1 }
    $1 == "localhost" && $2 == 0 && $3 == 3 { reader = 1 }
    END { exit !(domain && reader) }
' "$output" && ! grep '^\*localhost' "$output" >/dev/null; then
    printcount "ok" "- single-label host without a connection start"
else
    printcount "not ok" "- single-label host without a connection start"
    cat "$output"
fi

# A process ID is local to the news server that wrote the log.  The end of a
# session on one server must not clear the state of a session with the same
# process ID on another server, which is then denied.
cat >"$log" <<'EOF'
Dec  6 03:00:00 news1 innd: SERVER cancelled +id
Dec  6 03:00:01 news1 nnrpd[77]: reader.example.org (192.0.2.2) connect - port 119
Dec  6 03:00:02 news2 nnrpd[77]: reader.example.org (192.0.2.2) connect - port 119
Dec  6 03:01:00 news1 nnrpd[77]: reader.example.org group alt.test 3
Dec  6 03:01:01 news1 nnrpd[77]: reader.example.org exit articles 3 groups 1
Dec  6 03:01:02 news1 nnrpd[77]: reader.example.org times user 0.001 system 0.001 idle 0.0 elapsed 61.0
Dec  6 03:01:03 news2 nnrpd[77]: reader.example.org no_permission
Dec  6 03:01:03 news2 nnrpd[77]: reader.example.org times user 0.001 system 0.001 idle 0.0 elapsed 61.0
EOF
if run_innreport "$log" >"$output" 2>&1 && awk '
    $1 == "reader.example.org" && $2 == 1 && $3 == 3 { reader = 1 }
    END { exit !reader }
' "$output"; then
    printcount "ok" "- same process ID on two news servers"
else
    printcount "not ok" "- same process ID on two news servers"
    cat "$output"
fi

# A diagnostic ending in "no_permission", here a failed login for a user of
# that name, is not a denial.  The bad_auth line that follows it must still
# deny the session.
cat >"$log" <<'EOF'
Dec  6 03:00:00 news innd: SERVER cancelled +id
Dec  6 03:00:01 news nnrpd[11]: reader.example.org (192.0.2.2) connect - port 119
Dec  6 03:01:00 news nnrpd[11]: reader.example.org group alt.test 3
Dec  6 03:01:01 news nnrpd[11]: reader.example.org exit articles 3 groups 1
Dec  6 03:01:02 news nnrpd[11]: reader.example.org times user 0.001 system 0.001 idle 0.0 elapsed 61.0
Dec  6 03:01:03 news nnrpd[12]: reader.example.org (192.0.2.2) connect - port 119
Dec  6 03:01:04 news nnrpd[12]: reader.example.org auth: program error: ckpasswd: invalid password for user no_permission
Dec  6 03:01:04 news nnrpd[12]: reader.example.org bad_auth
Dec  6 03:01:05 news nnrpd[12]: reader.example.org times user 0.001 system 0.001 idle 0.0 elapsed 2.0
EOF
if run_innreport "$log" >"$output" 2>&1 && awk '
    $1 == "reader.example.org" && $2 == 1 && $3 == 3 { reader = 1 }
    $1 == "user" { user = 1 }
    END { exit !(reader && !user) }
' "$output"; then
    printcount "ok" "- diagnostic ending in no_permission is not a denial"
else
    printcount "not ok" "- diagnostic ending in no_permission is not a denial"
    cat "$output"
fi

# A client fails to authenticate, then logs in and reads five articles in the
# same session; another client of the same domain reads three.  The denied
# session is pruned with its articles.  Without process IDs, the articles
# cannot be told apart by session: a client with a denial line is pruned with
# all its articles once its denial lines are as many as its connections.
# Both logs give the same totals.
cat >"$log" <<'EOF'
Dec  6 03:00:00 news innd: SERVER cancelled +id
Dec  6 03:00:01 news nnrpd[11]: retry.example.org (192.0.2.11) connect - port 119
Dec  6 03:00:02 news nnrpd[11]: retry.example.org bad_auth
Dec  6 03:00:03 news nnrpd[11]: retry.example.org user alice
Dec  6 03:00:04 news nnrpd[12]: reader.example.org (192.0.2.12) connect - port 119
Dec  6 03:01:00 news nnrpd[11]: retry.example.org group alt.test 5
Dec  6 03:01:00 news nnrpd[12]: reader.example.org group alt.test 3
Dec  6 03:01:01 news nnrpd[11]: retry.example.org exit articles 5 groups 1
Dec  6 03:01:01 news nnrpd[11]: retry.example.org times user 0.001 system 0.001 idle 0.0 elapsed 60.0
Dec  6 03:01:02 news nnrpd[12]: reader.example.org exit articles 3 groups 1
Dec  6 03:01:02 news nnrpd[12]: reader.example.org times user 0.001 system 0.001 idle 0.0 elapsed 58.0
EOF
for pids in with without; do
    if [ "$pids" = without ]; then
        sed 's/nnrpd\[[0-9]*]/nnrpd/' "$log" >"$log.nopid"
        mv "$log.nopid" "$log"
    fi
    if run_innreport "$log" >"$output" 2>&1 && awk '
        /^NNRP readership statistics / { section = 1; next }
        /^$/ { section = 0 }
        section && $1 == "reader.example.org" && $2 == 1 && $3 == 3 {
            reader = 1
        }
        section && $1 == "retry.example.org" { retry = 1 }
        $1 == "*.example.org" && $2 == 1 && $3 == 3 { domain = 1 }
        END { exit !(reader && domain && !retry) }
    ' "$output"; then
        printcount "ok" "- denied then authenticated session, $pids PIDs"
    else
        printcount "not ok" "- denied then authenticated session, $pids PIDs"
        cat "$output"
    fi
done

# Without process IDs, a client whose session began before the log has no
# connection to subtract its denial from: it keeps its articles, and its
# domain is kept.
cat >"$log" <<'EOF'
Dec  6 03:00:00 news innd: SERVER cancelled +id
Dec  6 03:00:02 news nnrpd: retry.example.org bad_auth
Dec  6 03:01:00 news nnrpd: retry.example.org group alt.test 5
Dec  6 03:01:01 news nnrpd: retry.example.org exit articles 5 groups 1
Dec  6 03:01:01 news nnrpd: retry.example.org times user 0.001 system 0.001 idle 0.0 elapsed 60.0
EOF
if run_innreport "$log" >"$output" 2>&1 && awk '
    $1 == "retry.example.org" && $2 == 0 && $3 == 5 { reader = 1 }
    $1 == "*.example.org" && $2 == 0 && $3 == 5 { domain = 1 }
    END { exit !(reader && domain) }
' "$output"; then
    printcount "ok" "- denied session without PIDs before the log start"
else
    printcount "not ok" "- denied session without PIDs before the log start"
    cat "$output"
fi

# A log combined from two news servers, only one of which logs process IDs.
# The client is denied in a session on news-a, and reads in a session on
# news-b that began before the log.  The denial has a session identifier, so
# the articles of news-b, without one, are not taken as denied: the client
# and its domain are kept with no connection and five articles.
cat >"$log" <<'EOF'
Dec  6 03:00:00 news-a innd: SERVER cancelled +id
Dec  6 03:00:01 news-a nnrpd[11]: reader.example.org (192.0.2.11) connect - port 119
Dec  6 03:00:02 news-a nnrpd[11]: reader.example.org bad_auth
Dec  6 03:00:03 news-a nnrpd[11]: reader.example.org times user 0.001 system 0.001 idle 0.0 elapsed 2.0
Dec  6 03:01:00 news-b nnrpd: reader.example.org group alt.test 5
Dec  6 03:01:01 news-b nnrpd: reader.example.org exit articles 5 groups 1
Dec  6 03:01:01 news-b nnrpd: reader.example.org times user 0.001 system 0.001 idle 0.0 elapsed 60.0
EOF
if run_innreport "$log" >"$output" 2>&1 && awk '
    $1 == "reader.example.org" && $2 == 0 && $3 == 5 { reader = 1 }
    $1 == "*.example.org" && $2 == 0 && $3 == 5 { domain = 1 }
    END { exit !(reader && domain) }
' "$output"; then
    printcount "ok" "- denial with a PID and articles without one"
else
    printcount "not ok" "- denial with a PID and articles without one"
    cat "$output"
fi

# Now only news-b logs process IDs.  A denial on news-a must not remove
# the same client's connection or articles on news-b, even when one of the
# sessions began before the log or news-a logged more than one denial.
for starts in news-b news-a both; do
    a='news-a nnrpd: reader.example.org'
    b='news-b nnrpd[31]: reader.example.org'
    connections=0
    {
        echo "Dec  6 03:00:00 news-a innd: SERVER cancelled +id"
        if [ "$starts" != news-b ]; then
            echo "Dec  6 03:00:01 $a (192.0.2.11) connect - port 119"
        fi
        echo "Dec  6 03:00:02 $a bad_auth"
        if [ "$starts" = both ]; then
            echo "Dec  6 03:00:03 $a bad_auth"
        fi
        if [ "$starts" != news-a ]; then
            echo "Dec  6 03:00:04 $b (192.0.2.11) connect - port 119"
            connections=1
        fi
        echo "Dec  6 03:01:00 $b group alt.test 100"
        echo "Dec  6 03:01:01 $b exit articles 100 groups 1"
        echo "Dec  6 03:01:02 $b times user 0.001 system 0.001 idle 0.0 elapsed 58.0"
    } >"$log"
    if run_innreport "$log" >"$output" 2>&1 && awk -v n="$connections" '
        $1 == "reader.example.org" && $2 == n && $3 == 100 { reader = 1 }
        $1 == "*.example.org" && $2 == n && $3 == 100 { domain = 1 }
        END { exit !(reader && domain) }
    ' "$output"; then
        printcount "ok" "- denial without a PID, connect on $starts"
    else
        printcount "not ok" "- denial without a PID, connect on $starts"
        cat "$output"
    fi
done

# Two clients of a domain: y reads ten articles in one session and is denied
# in another; x is denied three times in its only session.  Only x is pruned.
# Without process IDs, the three denial lines of x count as three denied
# connections, more than x has: the domain keeps y's connection and articles.
# With process IDs, the report is the same; that run is a control.
cat >"$log" <<'EOF'
Dec  6 03:00:00 news innd: SERVER cancelled +id
Dec  6 03:00:01 news nnrpd[21]: y.example.org (192.0.2.21) connect - port 119
Dec  6 03:00:02 news nnrpd[21]: y.example.org group alt.test 10
Dec  6 03:00:03 news nnrpd[21]: y.example.org exit articles 10 groups 1
Dec  6 03:00:04 news nnrpd[21]: y.example.org times user 0.001 system 0.001 idle 0.0 elapsed 3.0
Dec  6 03:00:05 news nnrpd[22]: y.example.org (192.0.2.21) connect - port 119
Dec  6 03:00:06 news nnrpd[22]: y.example.org bad_auth
Dec  6 03:00:07 news nnrpd[22]: y.example.org times user 0.001 system 0.001 idle 0.0 elapsed 2.0
Dec  6 03:00:08 news nnrpd[31]: x.example.org (192.0.2.31) connect - port 119
Dec  6 03:00:09 news nnrpd[31]: x.example.org bad_auth
Dec  6 03:00:10 news nnrpd[31]: x.example.org bad_auth
Dec  6 03:00:11 news nnrpd[31]: x.example.org bad_auth
Dec  6 03:00:12 news nnrpd[31]: x.example.org times user 0.001 system 0.001 idle 0.0 elapsed 4.0
EOF
for pids in with without; do
    if [ "$pids" = without ]; then
        sed 's/nnrpd\[[0-9]*]/nnrpd/' "$log" >"$log.nopid"
        mv "$log.nopid" "$log"
    fi
    if run_innreport "$log" >"$output" 2>&1 && awk '
        /^NNRP readership statistics / { section = 1; next }
        /^$/ { section = 0 }
        section && $1 == "y.example.org" && $2 == 1 && $3 == 10 { y = 1 }
        section && $1 == "x.example.org" { x = 1 }
        $1 == "*.example.org" && $2 == 1 && $3 == 10 { domain = 1 }
        END { exit !(y && domain && !x) }
    ' "$output"; then
        printcount "ok" "- client denied more often than connected, $pids PIDs"
    else
        printcount "not ok" "- client denied more often than connected, $pids PIDs"
        cat "$output"
    fi
done

# A log timestamped in UTC (offset +00:00) must be reported in the host's
# local time, so an event does not land in the wrong hour.  In a fixed
# UTC+2 zone, 04:15 UTC is 06:15 local; the buggy conversion shifted it the
# other way to 02:15.  The report's date range shows the hour.  Use a POSIX
# TZ (the offset sign is inverted) so the test needs no zoneinfo database,
# which a minimal or musl-based host may lack.
cat >"$log" <<'EOF'
2023-07-23T04:15:01+00:00 news nnrpd[11]: reader.example.org (192.0.2.2) connect - port 119
2023-07-23T04:15:02+00:00 news nnrpd[11]: reader.example.org exit articles 3 groups 1
2023-07-23T04:15:03+00:00 news nnrpd[11]: reader.example.org times user 0.001 system 0.001 idle 0.0 elapsed 2.0
EOF
TZ=XXX-2
export TZ
if run_innreport "$log" >"$output" 2>&1 \
    && grep 'from Jul 23 06:' "$output" >/dev/null; then
    printcount "ok" "- UTC timestamps reported in local time"
else
    printcount "not ok" "- UTC timestamps reported in local time"
    cat "$output"
fi
unset TZ

# A parser module without collect_session() is called with the six arguments
# of collect().  Copy the module without that function, failing if collect()
# receives any other number of arguments.
lib="innreport.lib"
rm -rf "$lib"
mkdir "$lib"
cp "$scripts/innreport-display.conf" "$lib/"
"$perl" -ne '
    $skip = 1 if /^# collect_session:/;
    if ($skip) { $skip = 0 if /^}/; next }
    print;
    print "    die \"collect got \" . \@_ . \" arguments\\n\" if \@_ != 6;\n"
      if /^sub collect\(/;
' "$scripts/innreport_inn.pm" >"$lib/innreport_inn.pm"
sed 's|^\( *libpath *\)"[^"]*";|\1"'"$lib"'";|' "$data/innreport.conf" \
    >"$lib/innreport.conf"
if ! grep '^sub collect_session' "$lib/innreport_inn.pm" >/dev/null \
    && grep 'collect got' "$lib/innreport_inn.pm" >/dev/null \
    && grep "libpath *\"$lib\"" "$lib/innreport.conf" >/dev/null \
    && "$perl" -e '
        $INN::Config::version = "INN test suite";
        $INN::Config::pathhttp = ".";
        my $script = shift;
        do $script;
        die $@ if $@;
    ' "$innreport" -f "$lib/innreport.conf" -notdaily "$data/news.notice" \
        >"$output" 2>&1 \
    && grep '^NNRP readership statistics' "$output" >/dev/null; then
    printcount "ok" "- module with six-argument collect"
else
    printcount "not ok" "- module with six-argument collect"
    cat "$output"
fi
rm -rf "$lib"

# innreport records the time of day of each cnfsstat reading as seconds
# since midnight, so a reading at 00:00:00 is stored as a zero.  The
# fill-rate accumulator must treat a stored zero as a real previous reading,
# not as an absent one: the interval that follows a midnight reading is a
# valid sample and must be counted.  Two readings of one buffer at a constant
# size, the first at midnight, add 60 of 1000 Mbytes over 600 seconds, a rate
# of 102.40 KB/sec.  With the bug the sample is dropped, the buffer has no
# samples, and the KB/sec and Days columns read 0.00.
cat >"$log" <<'EOF'
Dec  6 00:00:00 news innd: SERVER cancelled +id
Dec  6 00:00:00 news cnfsstat: Class CLS for groups matching * Buffer CNFSMID, len: 1000.00 Mbytes, used: 100.00 Mbytes (10.0%)   0 cycles
Dec  6 00:10:00 news cnfsstat: Class CLS for groups matching * Buffer CNFSMID, len: 1000.00 Mbytes, used: 160.00 Mbytes (16.0%)   0 cycles
EOF
if run_innreport "$log" >"$output" 2>&1; then
    printcount "ok" "- cnfsstat report after a midnight reading"
else
    printcount "not ok" "- cnfsstat report after a midnight reading"
    cat "$output"
fi
if awk '
    /^CNFS buffer status:/ { section = 1; next }
    /^$/ { section = 0 }
    section && $1 == "CNFSMID" {
        for (i = 1; i <= NF; i++)
            if ($i == "102.40") rate = 1
    }
    END { exit !rate }
' "$output"; then
    printcount "ok" "- fill-rate sample kept after a midnight reading"
else
    printcount "not ok" "- fill-rate sample kept after a midnight reading"
    cat "$output"
fi

# Write HTML reports to an empty scratch directory, with the archive option
# unset or set to the first argument, graphs wanted or not (second argument),
# on the log.  The texts drawn with GD are kept in the file "drawn".
html="innreport-html"
html_conf="innreport-html.conf"
run_html() {
    rm -rf "$html"
    mkdir "$html" "$html/pics"
    add_html "$1" "$2"
}

# The same, keeping the reports already in the directory.  The other
# arguments are given to innreport.
add_html() {
    archive_value="$1"
    graph_value="$2"
    shift 2
    sed -e '/^};$/d' -e '/^ *html /d' -e '/^ *html_dir /d' \
        -e '/^ *graph /d' -e '/^ *archive /d' "$config" >"$html_conf"
    cat >>"$html_conf" <<EOF
    html true;
    html_dir "$html";
    graph $graph_value;
    ${archive_value:+archive $archive_value;}
};
EOF
    "$perl" -e '
        $INN::Config::version = "INN test suite";
        $INN::Config::pathhttp = ".";
        my $script = shift;
        my $drawn = shift;
        if (eval { require GD }) {
            no warnings "redefine";
            my $string = \&GD::Image::string;
            *GD::Image::string = sub {
                open(my $fh, ">>", $drawn) or die;
                print $fh "$_[4]\n";
                close $fh;
                $string->(@_);
            };
        }
        do $script;
        die $@ if $@;
    ' "$innreport" "$html/drawn" -f "$html_conf" -notdaily "$@" "$log" \
        >"$output" 2>&1
}

# With archive false, only the latest report is kept, without a date in its
# file name.  By default and with archive true, the file name has the date.
cp "$data/news.notice" "$log"
archive=true
run_html false false || archive=false
[ -f "$html/news-notice.html" ] || archive=false
for value in '' true; do
    run_html "$value" false || archive=false
    [ -f "$html/news-notice.html" ] && archive=false
    ls "$html"/news-notice.*.12.06-*.html >/dev/null 2>&1 || archive=false
done
if $archive; then
    printcount "ok" "- archive option"
else
    printcount "not ok" "- archive option"
    cat "$output"
fi

# A report written while archiving is off is listed in addition to the dated
# ones that cycle keeps, and no longer once archiving resumes.  The index and
# innreport.db have the same reports, which all exist.
listed=true
for cycle in 1 2; do
    rm -rf "$html"
    mkdir "$html"
    for run in 6:true 7:false 8:true 9:true; do
        day=${run%:*}
        sed "s/^Dec  6/Dec  $day/" "$data/news.notice" >"$log"
        add_html "${run#*:}" false -cycle $cycle || listed=false
        case $cycle:$day in
        ?:6) expected='06 ' ;;
        ?:7) expected='undated 06 ' ;;
        1:*) expected="0$day " ;;
        2:8) expected='08 06 ' ;;
        2:9) expected='09 08 ' ;;
        esac
        sed 's/|.*//' "$html/innreport.db" >"$html/files.db"
        sed 's/href="/\
&/g' "$html/index.html" | sed -n 's/^href="\(news-notice[^"]*\)".*/\1/p' \
            >"$html/files.index"
        diff "$html/files.db" "$html/files.index" || listed=false
        found=$(sed -e 's/^news-notice\.html$/undated/' \
            -e 's/^news-notice\..*\.12\.\([0-9]*\)-.*/\1/' \
            "$html/files.db" | tr '\n' ' ')
        if [ "$found" != "$expected" ]; then
            echo "cycle $cycle, day $day: listed $found, not $expected"
            listed=false
        fi
        while read -r file; do
            [ -f "$html/$file" ] || listed=false
        done <"$html/files.db"
    done
done
if $listed; then
    printcount "ok" "- reports listed when archiving stops and resumes"
else
    printcount "not ok" "- reports listed when archiving stops and resumes"
fi

# The label of the size graph is KB/sec, and its factor turns bytes per hour
# into that unit.
if awk '
    $1 == "data" { name = factor = "" }
    $1 == "name" { name = $2 }
    $1 == "factor" { factor = $2 }
    $1 == "value" && $2 == "\"%inn_flow_size\";" {
        found = (name == "\"KB/sec\";" && factor == "3686400;")
    }
    END { exit !found }
' "$scripts/innreport-display.conf"; then
    printcount "ok" "- unit of the size graph"
else
    printcount "not ok" "- unit of the size graph"
fi

if "$perl" -e 'exit(eval { require GD } ? 0 : 1)'; then
    # Without a dated report, there is no data for the graphs of the index.
    if run_html false true && [ -f "$html/index.html" ] \
        && ! grep '<img' "$html/index.html" >/dev/null \
        && run_html true true \
        && grep '<img' "$html/index.html" >/dev/null; then
        printcount "ok" "- index without data for its graphs"
    else
        printcount "not ok" "- index without data for its graphs"
        cat "$output"
    fi

    # The hours of the graphs are in order when the report spans two months.
    cat >"$log" <<'EOF'
Jan 31 22:30:00.000 + peer.example.net <1@example.net> 1000 inn.example.org
Jan 31 23:10:00.000 + peer.example.net <2@example.net> 1000 inn.example.org
Feb  1 00:10:00.000 + peer.example.net <3@example.net> 1000 inn.example.org
Feb  1 01:50:00.000 + peer.example.net <4@example.net> 1000 inn.example.org
EOF
    if run_html true true; then
        hours=$(grep '^[0-9][0-9]$' "$html/drawn" | sed 4q | tr '\n' ' ')
    else
        hours=
    fi
    if [ "$hours" = "22 23 00 01 " ]; then
        printcount "ok" "- hours in order at the end of a month"
    else
        printcount "not ok" "- hours in order at the end of a month"
        echo "hours: $hours"
        cat "$output"
    fi

    # A graph whose keys are not dates is sorted in alphabetical order.
    lib="innreport.lib"
    rm -rf "$lib"
    mkdir "$lib"
    cp "$scripts/innreport_inn.pm" "$lib/"
    echo 'our %test_days = qw(Mon 1 Tue 2 Wed 3 Thu 4 Fri 5 Sat 6 Sun 7);
our %test_labels = map { $_ => $_ } keys %test_days;
1;' >>"$lib/innreport_inn.pm"
    cp "$scripts/innreport-display.conf" "$lib/"
    cat >>"$lib/innreport-display.conf" <<'EOF'
section test_days {
    title     "Test days:";
    data      "%test_days";
    column {
        name          "Day";
        format        "%s";
        value         "$key";
        format_total  "%s";
        total         "$num";
    };
    graph {
        title         "Test days";
        type          histo;
        data {
            name        "Days";
            value       "%test_labels";
        };
        data {
            name        "Count";
            factor      1;
            value       "%test_days";
        };
    };
};
EOF
    sed 's|^\( *libpath *\)"[^"]*";|\1"'"$lib"'";|' "$config" >"$lib/conf"
    saved="$config"
    config="$lib/conf"
    if run_html true true; then
        days=$(grep '^[MTWFS][a-z][a-z]$' "$html/drawn" | tr '\n' ' ')
    else
        days=
    fi
    config="$saved"
    if [ "$days" = "Fri Mon Sat Sun Thu Tue Wed " ]; then
        printcount "ok" "- graph with keys that are not dates"
    else
        printcount "not ok" "- graph with keys that are not dates"
        echo "days: $days"
        cat "$output"
    fi
    rm -rf "$lib"
else
    printcount "ok" "# skip GD required for graphs"
    printcount "ok" "# skip GD required for graphs"
    printcount "ok" "# skip GD required for graphs"
fi
rm -rf "$html" "$html_conf"

# Write HTML reports in the modern style to a scratch directory.
html="innreport-html"
rm -rf "$html"
mkdir "$html"
modern="innreport-modern.conf"
sed -e '/^};$/d' -e '/^ *html /d' -e '/^ *html_dir /d' -e '/^ *graph /d' \
    -e '/^ *archive /d' "$config" >"$modern"
make_walker_log >"$log"
cat >>"$modern" <<EOF
    html true;
    graph true;
    archive true;
    html_dir "$html";
    html_style "modern";
};
EOF
"$perl" -e '
    $INN::Config::version = "INN test suite";
    $INN::Config::pathhttp = ".";
    my $script = shift;
    do $script;
    die $@ if $@;
 ' "$innreport" -f "$modern" -notdaily "$log" >"$output" 2>&1
if [ $? = 0 ]; then
    printcount "ok" "- modern HTML style runs"
else
    printcount "not ok" "- modern HTML style runs"
fi

# The text report does not depend on the HTML style.
if diff "$data/news.notice.ok" "$output"; then
    printcount "ok" "- text report unchanged with modern HTML"
else
    printcount "not ok" "- text report unchanged with modern HTML"
fi

# The report and index pages are well-formed HTML5 without scripts: every
# element is closed in order, except the void elements.
page=
for file in "$html"/news-notice*.html; do
    page="$file"
done
if [ -f "$page" ] && [ -f "$html/index.html" ] \
    && "$perl" -e '
        my %void = map { $_ => 1 } qw(br hr img input link meta);
        foreach my $file (@ARGV) {
            open(my $fh, "<", $file) or die "$file: $!\n";
            local $/;
            my $text = <$fh>;
            close $fh;
            die "$file: no doctype\n" unless $text =~ /^<!DOCTYPE html>/;
            die "$file: script\n" if $text =~ /<script/i;
            $text =~ s/<!--.*?-->//gs;
            my @open;
            while ($text =~ m{<(/?)([a-zA-Z][\w-]*)[^>]*?(/?)>}g) {
                my ($end, $tag, $empty) = ($1, lc $2, $3);
                next if $empty || $void{$tag};
                if ($end) {
                    my $last = pop @open;
                    die "$file: </$tag> closes <$last>\n"
                      unless defined $last && $last eq $tag;
                } else {
                    push @open, $tag;
                }
            }
            die "$file: unclosed @open\n" if @open;
        }
    ' "$page" "$html/index.html"; then
    printcount "ok" "- modern pages well-formed without scripts"
else
    printcount "not ok" "- modern pages well-formed without scripts"
fi

# The new sections are in the page, with their charts, short titles, share
# bars, and the theme switch on its default choice.
if grep 'id="nnrpd_tls"' "$page" >/dev/null \
    && grep 'id="nnrpd_walker"' "$page" >/dev/null \
    && grep '<svg' "$page" >/dev/null \
    && grep '<summary>Readers<' "$page" >/dev/null \
    && grep 'prefers-color-scheme:dark' "$page" >/dev/null \
    && grep 'id="theme-auto" checked' "$page" >/dev/null \
    && grep '^@media print{:root{color-scheme:light;' "$page" >/dev/null \
    && [ "$(grep -o ' checked' "$page" | wc -l)" -eq 1 ] \
    && grep '<span class="bar">' "$page" >/dev/null; then
    printcount "ok" "- modern page has new sections and charts"
else
    printcount "not ok" "- modern page has new sections and charts"
fi

# The history file has a line for this report.
if grep '^date=.* file=news-notice[^ ]*\.html in_offered=' \
    "$html/innreport-history.db" >/dev/null; then
    printcount "ok" "- history file written"
else
    printcount "not ok" "- history file written"
fi

# A report for the next day, with markup in a reader host name, compares
# with the first one, the two reports link to each other, the server name
# is shown escaped, and the group walker among the readers is marked.
first="$page"
sed 's/^Dec  6/Dec  7/' "$data/news.notice" >"$log"
cat >>"$log" <<'EOF2'
Dec  7 03:00:00 news nnrpd[120]: <i>evil&"host (192.0.2.70) connect - port 119
Dec  7 03:00:01 news nnrpd[120]: <i>evil&"host exit articles 0 groups 0
Dec  7 03:00:01 news nnrpd[120]: <i>evil&"host times user 0.010 system 0.010 idle 0.000 elapsed 1.000
EOF2
"$perl" -e '
    $INN::Config::version = "INN test suite";
    $INN::Config::pathhttp = ".";
    $INN::Config::pathhost = "news<&>.example";
    my $script = shift;
    do $script;
    die $@ if $@;
 ' "$innreport" -f "$modern" -notdaily "$log" >"$output" 2>&1
page=
for file in "$html"/news-notice*.html; do
    page="$file"
done
if [ "$(grep -c '^date=' "$html/innreport-history.db")" = 2 ] \
    && grep 'vs Dec 6' "$page" >/dev/null \
    && grep '&larr; Dec 6<' "$page" >/dev/null \
    && grep "href=\"${page##*/}\">Dec 7 &rarr;<" "$first" >/dev/null \
    && ! grep '&larr;' "$first" >/dev/null \
    && ! grep 'Dec [0-9]* &rarr;' "$page" >/dev/null \
    && grep 'news&lt;&amp;&gt;\.example' "$page" >/dev/null \
    && grep 'reader1.example.com <span class="tag">group walker<' \
        "$page" >/dev/null; then
    printcount "ok" "- second report compares with the first"
else
    printcount "not ok" "- second report compares with the first"
fi
if grep '&lt;i&gt;evil&amp;&quot;host' "$page" >/dev/null \
    && ! grep '<i>evil' "$page" >/dev/null; then
    printcount "ok" "- log text escaped in modern pages"
else
    printcount "not ok" "- log text escaped in modern pages"
fi

# With -cycle 1, the history keeps only the latest report.
sed 's/^Dec  6/Dec  8/' "$data/news.notice" >"$log"
"$perl" -e '
    $INN::Config::version = "INN test suite";
    $INN::Config::pathhttp = ".";
    my $script = shift;
    do $script;
    die $@ if $@;
 ' "$innreport" -f "$modern" -notdaily -cycle 1 "$log" >"$output" 2>&1
if [ "$(grep -c '^date=' "$html/innreport-history.db")" = 1 ] \
    && grep '^date=....-12-08 ' "$html/innreport-history.db" >/dev/null; then
    printcount "ok" "- history trimmed with cycle"
else
    printcount "not ok" "- history trimmed with cycle"
fi

# With html_theme "dark", the pages start with the dark colours.
awk '{ print }
    /^ *html_style "modern";$/ { print "    html_theme \"dark\";" }' \
    "$modern" >"$modern.dark"
"$perl" -e '
    $INN::Config::version = "INN test suite";
    $INN::Config::pathhttp = ".";
    my $script = shift;
    do $script;
    die $@ if $@;
 ' "$innreport" -f "$modern.dark" -notdaily "$log" >"$output" 2>&1
page=
for file in "$html"/news-notice*.html; do
    page="$file"
done
if grep 'html_theme "dark"' "$modern.dark" >/dev/null \
    && grep '^:root{color-scheme:dark;' "$page" >/dev/null \
    && ! grep '^:root{color-scheme:light' "$page" >/dev/null \
    && grep 'id="theme-dark" checked' "$page" >/dev/null; then
    printcount "ok" "- dark theme"
else
    printcount "not ok" "- dark theme"
fi

# Run innreport with a modern-style configuration file (first argument) on
# a log; the other arguments are given to innreport.
run_modern() {
    "$perl" -e '
        $INN::Config::version = "INN test suite";
        $INN::Config::pathhttp = $ENV{STATUS_HTTP} || ".";
        $INN::Config::pathlog = $ENV{STATUS_LOG} || ".";
        my $script = shift;
        do $script;
        die $@ if $@;
    ' "$innreport" -f "$@" >"$output" 2>&1
}

# Write the sample log for the given day of December.
day_log() {
    sed "s/^Dec  6/Dec  $1/" "$data/news.notice"
}

# Empty the HTML directory.
reset_html() {
    rm -rf "$html"
    mkdir "$html"
}

# The page of the given day of December.
day_page() {
    for file in "$html"/news-notice.*.12.0"$1"-*.html; do
        echo "$file"
    done
}

# Every link to a report in the pages leads to an existing file.
links_exist() {
    for file in "$html"/*.html; do
        for target in $(sed 's/href="/\
&/g' "$file" | sed -n 's/^href="\(news-notice[^"]*\)".*/\1/p'); do
            if [ ! -f "$html/$target" ]; then
                echo "$file links to missing $target"
                return 1
            fi
        done
    done
}

# Each hour of the articles per hour chart has a bar of its own height, and
# the style of the small bars of the tables does not apply to the chart.
reset_html
day_log 6 >"$log"
if run_modern "$modern" -notdaily "$log" \
    && page=$(day_page 6) \
    && grep '<span class="bar">' "$page" >/dev/null \
    && grep '^span\.bar{' "$page" >/dev/null \
    && ! grep '^\.bar' "$page" >/dev/null \
    && "$perl" -e '
        local $/;
        my $text = <>;
        my @h = $text =~ /<rect class="bar"[^>]* height="([\d.]+)"/g;
        exit(@h >= 2 && $h[0] != $h[1] ? 0 : 1);
    ' "$page"; then
    printcount "ok" "- chart bars keep their size"
else
    printcount "not ok" "- chart bars keep their size"
    cat "$output"
fi

# Reports written out of order, and written again, link to their neighbours.
day_log 8 >"$log"
run_modern "$modern" -notdaily "$log"
day_log 7 >"$log"
run_modern "$modern" -notdaily "$log"
order=true
for again in no yes; do
    p6=$(day_page 6)
    p7=$(day_page 7)
    p8=$(day_page 8)
    if ! grep "href=\"${p7##*/}\">Dec 7 &rarr;<" "$p6" >/dev/null \
        || grep '&larr;' "$p6" >/dev/null \
        || ! grep "href=\"${p6##*/}\">&larr; Dec 6<" "$p7" >/dev/null \
        || ! grep "href=\"${p8##*/}\">Dec 8 &rarr;<" "$p7" >/dev/null \
        || ! grep "href=\"${p7##*/}\">&larr; Dec 7<" "$p8" >/dev/null \
        || grep 'Dec [0-9]* &rarr;' "$p8" >/dev/null; then
        order=false
    fi
    [ "$again" = yes ] || run_modern "$modern" -notdaily "$log"
done
if $order && links_exist; then
    printcount "ok" "- reports out of order link to each other"
else
    printcount "not ok" "- reports out of order link to each other"
fi

# With graphs, the cards and the index page have charts; without them, they
# keep their numbers only.
graphs=true
grep '<svg class="spark"' "$(day_page 8)" >/dev/null || graphs=false
grep '<svg' "$html/index.html" >/dev/null || graphs=false
run_modern "$modern" -notdaily -nograph "$log"
for file in "$(day_page 7)" "$html/index.html"; do
    grep 'class="card"' "$file" >/dev/null || graphs=false
    grep '<svg' "$file" >/dev/null && graphs=false
done
if $graphs; then
    printcount "ok" "- no charts with -nograph"
else
    printcount "not ok" "- no charts with -nograph"
fi

# Reports deleted by -cycle are no longer linked from those that are left.
day_log 9 >"$log"
run_modern "$modern" -notdaily -cycle 2 "$log"
p8=$(day_page 8)
p9=$(day_page 9)
if [ ! -f "$(day_page 7)" ] && [ -f "$p8" ] && [ -f "$p9" ] \
    && ! grep '&larr;' "$p8" >/dev/null \
    && grep "href=\"${p8##*/}\">&larr; Dec 8<" "$p9" >/dev/null \
    && links_exist \
    && run_modern "$modern" -notdaily -cycle 1 "$log" \
    && [ ! -f "$p8" ] \
    && ! grep '&larr;' "$p9" >/dev/null \
    && grep 'vs Dec 8' "$p9" >/dev/null \
    && links_exist; then
    printcount "ok" "- no links to reports deleted by cycle"
else
    printcount "not ok" "- no links to reports deleted by cycle"
fi

# Damaged history lines neither count as reports nor stop innreport.
reset_html
day_log 6 >"$log"
run_modern "$modern" -notdaily "$log"
cat >>"$html/innreport-history.db" <<'EOF'
date=2026-02-30 file=news-notice.bad.html in_offered=5
date=2026-12-07
EOF
sed 's/in_offered=[0-9]*/in_offered=x/' "$html/innreport-history.db" \
    >"$html/history.new"
mv "$html/history.new" "$html/innreport-history.db"
day_log 8 >"$log"
if run_modern "$modern" -notdaily -cycle 2 "$log" \
    && [ "$(grep -c '^date=' "$html/innreport-history.db")" = 2 ] \
    && [ -f "$(day_page 6)" ] \
    && grep 'file=news-notice\.[0-9]*\.12\.06-' "$html/innreport-history.db" \
        >/dev/null \
    && grep 'vs Dec 6' "$(day_page 8)" >/dev/null; then
    printcount "ok" "- damaged history lines ignored"
else
    printcount "not ok" "- damaged history lines ignored"
    cat "$output"
fi

# The TLS card shows the same ratio as the table, even above 100%.
reset_html
cat >"$log" <<'EOF'
Dec  6 03:00:00 news innd: SERVER cancelled +id
Dec  6 03:00:01 news nnrpd[120]: starttls: TLSv1.3 with cipher TLS_AES_128_GCM_SHA256 (128/128 bits) no authentication
Dec  6 03:00:02 news nnrpd[120]: reader.example.org exit articles 3 groups 1
Dec  6 03:00:03 news nnrpd[121]: reader.example.org (192.0.2.2) connect - port 119
Dec  6 03:00:04 news nnrpd[121]: starttls: TLSv1.3 with cipher TLS_AES_128_GCM_SHA256 (128/128 bits) no authentication
Dec  6 03:00:05 news nnrpd[121]: reader.example.org exit articles 3 groups 1
EOF
if run_modern "$modern" -notdaily "$log" \
    && page=$(day_page 6) \
    && grep 'TLS per connection</div><div class="v">200\.0%<' "$page" \
        >/dev/null \
    && grep '<td class="n">200\.0%<' "$page" >/dev/null; then
    printcount "ok" "- TLS ratio above 100% as in the table"
else
    printcount "not ok" "- TLS ratio above 100% as in the table"
    cat "$output"
fi

# Use a changed display configuration: one section with html true, one with
# html false, a total and a group heading that depend on the key they are
# evaluated with, and an index with its feeds in another order.
lib="innreport.lib"
rm -rf "$lib"
mkdir "$lib"
cp "$scripts/innreport_inn.pm" "$scripts/innreport_html5.pm" "$lib/"
echo 'our %test_days = qw(Mon 1 Tue 2 Wed 3 Thu 4 Fri 5 Sat 6 Sun 7);
our %test_labels = map { $_ => $_ } keys %test_days;
1;' >>"$lib/innreport_inn.pm"
"$perl" -pe '
    $_ .= "    html true;\n" if /^section nnrpd_tls \{/;
    $_ .= "    html false;\n" if /^section nnrpd_hourly \{/;
    s/innd_(offered|accepted)\b/innfeed_$1/g if 1 .. /^section (?!index)/;
' "$scripts/innreport-display.conf" >"$lib/innreport-display.conf"
cat >>"$lib/innreport-display.conf" <<'EOF'
section test_total {
    title     "Test total:";
    data      "%nnrpd_tls_sessions";
    sort      "$a cmp $b";
    top_html  1;
    top_text  3;
    column {
        name          "Key";
        format        "%s";
        value         "$key";
        format_total  "LAST %s";
        total         "$key";
    };
};
section test_heading {
    title     "Test heading:";
    data      "%innd_misc_stat";
    double    true;
    column {
        primary       true;
        name          "Event";
        format        "HEADING %s";
        value         "$key2";
        format_total  "%s";
        total         "$num";
    };
    column {
        name          "Server";
        format        "%s";
        value         "$key2";
        total         "$num";
    };
};
section test_days {
    title     "Test days:";
    data      "%test_days";
    column {
        name          "Day";
        format        "%s";
        value         "$key";
        format_total  "%s";
        total         "$num";
    };
    graph {
        title         "Test days";
        type          histo;
        data {
            name        "Days";
            value       "%test_labels";
        };
        data {
            name        "Count";
            factor      1;
            value       "%test_days";
        };
    };
};
EOF
custom="innreport-custom.conf"
sed 's|^\( *libpath *\)"[^"]*";|\1"'"$lib"'";|' "$modern" >"$custom"
sed 's/^    html true;$/    html false;/' "$custom" >"$custom.false"

# Both styles show the same sections, whether those without their own html
# setting are wanted or not.
make_walker_log >"$log"
sections=true
for conf in "$custom" "$custom.false"; do
    for style in classic modern; do
        reset_html
        run_modern "$conf" -notdaily -html -nograph -style "$style" "$log" \
            || sections=false
        page=$(day_page 6)
        sed -e 's/<div id="/\
&/g' -e 's/<details class="sec" id="/\
&/g' "$page" | sed -n \
            -e 's/^<div id="\([a-z_0-9]*\)" class="ir-section".*/\1/p' \
            -e 's/^<details class="sec" id="\([a-z_0-9]*\)".*/\1/p' \
            | grep -v '^unrecognize$' | sort >"$lib/$style"
    done
    diff "$lib/classic" "$lib/modern" || sections=false
    grep '^nnrpd_tls$' "$lib/modern" >/dev/null || sections=false
    grep '^nnrpd_hourly$' "$lib/modern" >/dev/null && sections=false
    if [ "$conf" = "$custom" ]; then
        [ "$(wc -l <"$lib/modern")" -gt 10 ] || sections=false
    else
        [ "$(wc -l <"$lib/modern")" -eq 1 ] || sections=false
    fi
done
if $sections; then
    printcount "ok" "- same sections in both styles"
else
    printcount "not ok" "- same sections in both styles"
fi

# Totals and group headings are the same as in the text report.
cat >>"$log" <<'EOF'
Dec  6 03:59:00 news innd: peer1.example.net:20 bad_messageid x
EOF
reset_html
run_modern "$custom" -notdaily "$log"
page=$(day_page 6)
last=$(sed -n 's/^\(LAST .*[^ ]\) *$/\1/p' "$output")
heading=$(sed -n 's/^\(HEADING peer.*[^ ]\) *$/\1/p' "$output" | sed 1q)
if [ -n "$last" ] && [ -n "$heading" ] \
    && grep ">$last<" "$page" >/dev/null \
    && grep ">$heading<" "$page" >/dev/null; then
    printcount "ok" "- totals and headings as in the text report"
else
    printcount "not ok" "- totals and headings as in the text report"
    echo "last='$last' heading='$heading'"
fi

# A chart whose keys are not dates is sorted in alphabetical order.
days=$(sed 's/<title>/\
&/g' "$page" | sed -n 's/^<title>\([MTWFS][a-z][a-z]\): .*/\1/p' | tr '\n' ' ')
if [ "$days" = "Fri Mon Sat Sun Thu Tue Wed " ]; then
    printcount "ok" "- chart with keys that are not dates"
else
    printcount "not ok" "- chart with keys that are not dates"
    echo "days: $days"
fi

# The history file is filled from innreport.db when the index has its
# default columns, and starts empty when it does not.
seed=true
for conf in "$modern" "$custom"; do
    reset_html
    day_log 6 >"$log"
    run_modern "$conf" -notdaily "$log"
    rm -f "$html/innreport-history.db"
    day_log 7 >"$log"
    run_modern "$conf" -notdaily "$log"
    records=$(grep -c '^date=' "$html/innreport-history.db")
    if [ "$conf" = "$modern" ]; then
        [ "$records" = 2 ] || seed=false
        grep 'vs Dec 6' "$(day_page 7)" >/dev/null || seed=false
    else
        [ "$records" = 1 ] || seed=false
        grep 'vs Dec 6' "$(day_page 7)" >/dev/null && seed=false
    fi
done
if $seed; then
    printcount "ok" "- history filled from a default index only"
else
    printcount "not ok" "- history filled from a default index only"
fi
rm -rf "$lib" "$custom" "$custom.false"

# The status panel shows the newest of the two files innd can write.
status="innreport-status"
rm -rf "$status"
mkdir "$status"
printf 'Mode: paused old\n\n' >"$status/inn_status.html"
printf 'Mode: running new\n\n' >"$status/inn.status"
"$perl" -e 'my $t = time - 7200; utime($t, $t, shift) or die' \
    "$status/inn_status.html"
STATUS_HTTP="$status"
STATUS_LOG="$status"
export STATUS_HTTP STATUS_LOG
run_modern "$modern" -notdaily "$log"
newest=true
grep 'innd running new<' "$(day_page 7)" >/dev/null || newest=false
"$perl" -e 'my $t = time - 10800; utime($t, $t, shift) or die' \
    "$status/inn.status"
run_modern "$modern" -notdaily "$log"
grep 'innd paused old<' "$(day_page 7)" >/dev/null || newest=false
unset STATUS_HTTP STATUS_LOG
if $newest; then
    printcount "ok" "- status panel uses the newest file"
else
    printcount "not ok" "- status panel uses the newest file"
fi
rm -rf "$status"

# With -noarchive, there is a single report without links to others.
reset_html
if run_modern "$modern" -notdaily -noarchive "$log" \
    && [ -f "$html/news-notice.html" ] \
    && ! grep '[lr]arr;</a>\|>&larr;' "$html/news-notice.html" >/dev/null; then
    printcount "ok" "- single report without archive"
else
    printcount "not ok" "- single report without archive"
    cat "$output"
fi

# Without archiving, the index links the only report with its own date, also
# when a newer day was reported before it and when cycle drops its record.
single=true
for cycle in 0 1; do
    reset_html
    for day in 8 7; do
        day_log $day >"$log"
        run_modern "$modern" -notdaily -noarchive -cycle $cycle "$log" \
            || single=false
    done
    index="$html/index.html"
    grep 'href="news-notice\.html">Dec 7 report &rarr;<' "$index" \
        >/dev/null || single=false
    grep 'href="news-notice\.html">Dec 8' "$index" >/dev/null && single=false
    grep '<td class="t">Dec 8 ' "$index" >/dev/null || single=false
    if [ $cycle = 0 ]; then
        grep '<td class="t"><a href="news-notice\.html">Dec 7 ' "$index" \
            >/dev/null || single=false
    fi
done
if $single; then
    printcount "ok" "- single report linked with its own date"
else
    printcount "not ok" "- single report linked with its own date"
    cat "$output"
fi

# Reports written in the classic style between modern ones are added to the
# history, so that they are listed, compared with, and counted by cycle.
mixed=true
for cycle in 0 2; do
    reset_html
    day_log 6 >"$log"
    run_modern "$modern" -notdaily -cycle $cycle "$log" || mixed=false
    day_log 7 >"$log"
    run_modern "$modern" -notdaily -cycle $cycle -style classic -nograph \
        "$log" || mixed=false
    day_log 8 >"$log"
    run_modern "$modern" -notdaily -cycle $cycle "$log" || mixed=false
    p6=$(day_page 6)
    p7=$(day_page 7)
    p8=$(day_page 8)
    for file in "$p7" "$p8"; do
        grep "<td class=\"t\"><a href=\"${file##*/}\">" "$html/index.html" \
            >/dev/null || mixed=false
    done
    grep 'vs Dec 7' "$p8" >/dev/null || mixed=false
    if [ $cycle = 0 ]; then
        grep "<td class=\"t\"><a href=\"${p6##*/}\">" "$html/index.html" \
            >/dev/null || mixed=false
    else
        [ ! -f "$p6" ] || mixed=false
        grep '<td class="t">.*Dec 6 ' "$html/index.html" >/dev/null \
            && mixed=false
    fi
    links_exist || mixed=false
done
if $mixed; then
    printcount "ok" "- classic reports added to the modern index"
else
    printcount "not ok" "- classic reports added to the modern index"
    cat "$output"
fi

# The cards of a report compare with one written later for the day before.
reset_html
for day in 6 8 7; do
    day_log $day >"$log"
    run_modern "$modern" -notdaily "$log"
done
p8=$(day_page 8)
if grep 'vs Dec 7' "$p8" >/dev/null && ! grep 'vs Dec 6' "$p8" >/dev/null \
    && [ "$(grep -c '<section class="cards"' "$p8")" = 1 ] \
    && grep 'vs Dec 6' "$(day_page 7)" >/dev/null; then
    printcount "ok" "- cards updated after a report out of order"
else
    printcount "not ok" "- cards updated after a report out of order"
fi

# The hours of the chart are in order when the report spans two months.
reset_html
cat >"$log" <<'EOF'
Jan 31 22:30:00.000 + peer.example.net <1@example.net> 1000 inn.example.org
Jan 31 23:10:00.000 + peer.example.net <2@example.net> 1000 inn.example.org
Feb  1 00:10:00.000 + peer.example.net <3@example.net> 1000 inn.example.org
Feb  1 01:50:00.000 + peer.example.net <4@example.net> 1000 inn.example.org
EOF
run_modern "$modern" -notdaily "$log"
page=
for file in "$html"/news-notice*.html; do
    page="$file"
done
if "$perl" -e '
    local $/;
    my $text = <>;
    my ($svg) = $text =~ m{(<svg viewBox.*?</svg>)}s;
    my @hours = $svg =~ m{<title>(\d+): }g;
    print "hours: @hours\n";
    exit("@hours" eq "22 23 00 01" ? 0 : 1);
' "$page"; then
    printcount "ok" "- hours in order at the end of a month"
else
    printcount "not ok" "- hours in order at the end of a month"
    cat "$output"
fi

# The labels of the chart axes are the exact values of the ticks.
if "$perl" -e '
    my $module = shift;
    require $module;
    my %charts = (
        "0 62.5 125 187.5 250" =>
          innreport_html5::svg_bars("t", "u", ["00"], [240]),
        "0 1,250 2,500 3,750 5,000" =>
          innreport_html5::svg_bars("t", "u", ["00"], [4000]),
    );
    my @lines = (
        ["count", 10, "0 2.5 5 7.5 10"],
        ["count", 2400, "0 625 1.25k 1.875k 2.5k"],
        ["bytes", 2.4 * 1024**3, "0 640 MB 1.25 GB 1.875 GB 2.5 GB"],
        ["pct", 240, "0% 62.5% 125% 187.5% 250%"],
    );
    foreach (@lines) {
        my ($kind, $max, $want) = @$_;
        my $chart = {
            "title"  => "t",
            "kind"   => $kind,
            "series" => [{ "key" => "k", "class" => "s0" }],
        };
        my @records = map { { "date" => "2026-12-0$_", "k" => $max } } 1, 2;
        $charts{$want} = innreport_html5::svg_lines($chart, \@records);
    }
    foreach my $want (keys %charts) {
        my @ticks = $charts{$want} =~ m{text-anchor="end">([^<]*)<}g;
        die "got @ticks instead of $want\n" if "@ticks" ne $want;
    }
' "$scripts/innreport_html5.pm"; then
    printcount "ok" "- exact labels on chart axes"
else
    printcount "not ok" "- exact labels on chart axes"
fi

# The links to the previous and next reports skip a classic report, which
# has no such links.
reset_html
navigation=true
for run in 5:modern 6:modern 7:classic 8:modern; do
    day_log "${run%:*}" >"$log"
    run_modern "$modern" -notdaily -nograph -style "${run#*:}" "$log" \
        || navigation=false
done
p6=$(day_page 6)
p8=$(day_page 8)
if $navigation && grep "href=\"${p8##*/}\">Dec 8 &rarr;<" "$p6" >/dev/null \
    && grep "href=\"${p6##*/}\">&larr; Dec 6<" "$p8" >/dev/null \
    && grep 'vs Dec 7' "$p8" >/dev/null && links_exist; then
    printcount "ok" "- links between reports skip a classic one"
else
    printcount "not ok" "- links between reports skip a classic one"
    cat "$output"
fi

# The single report is not linked with the date of a former one, which a
# classic report has overwritten.
reset_html
overwritten=true
day_log 6 >"$log"
run_modern "$modern" -notdaily -noarchive "$log" || overwritten=false
grep '<a href="news-notice\.html">Dec 6 ' "$html/index.html" >/dev/null \
    || overwritten=false
day_log 7 >"$log"
run_modern "$modern" -notdaily -noarchive -nograph -style classic "$log" \
    || overwritten=false
day_log 8 >"$log"
run_modern "$modern" -notdaily "$log" || overwritten=false
if $overwritten && grep '<td class="t">Dec 6 ' "$html/index.html" >/dev/null \
    && ! grep 'href="news-notice\.html"' "$html/index.html" >/dev/null; then
    printcount "ok" "- overwritten report not linked"
else
    printcount "not ok" "- overwritten report not linked"
    cat "$output"
fi

# A report written again does not compare with itself, without archiving,
# nor when it was archived before.
itself=true
reset_html
for day in 6 7 8 7; do
    day_log $day >"$log"
    run_modern "$modern" -notdaily -noarchive "$log" || itself=false
done
grep 'vs Dec 6' "$html/news-notice.html" >/dev/null || itself=false
grep 'vs Dec 7' "$html/news-notice.html" >/dev/null && itself=false
reset_html
for run in 6:-archive 7:-archive 7:-noarchive; do
    day_log "${run%:*}" >"$log"
    run_modern "$modern" -notdaily "${run#*:}" "$log" || itself=false
done
for file in "$html/news-notice.html" "$html/index.html"; do
    grep 'vs Dec 6' "$file" >/dev/null || itself=false
    grep 'vs Dec 7' "$file" >/dev/null && itself=false
done
if $itself; then
    printcount "ok" "- report written again not compared with itself"
else
    printcount "not ok" "- report written again not compared with itself"
    cat "$output"
fi

# Cards updated after a report out of order keep or omit their charts as
# when their report was written.
charts=true
for first in -graph -nograph; do
    other=-nograph
    [ "$first" = -graph ] || other=-graph
    reset_html
    for run in "6:$first" "8:$first" "7:$other"; do
        day_log "${run%:*}" >"$log"
        run_modern "$modern" -notdaily "${run#*:}" "$log" || charts=false
    done
    p8=$(day_page 8)
    grep 'vs Dec 7' "$p8" >/dev/null || charts=false
    if [ "$first" = -graph ]; then
        grep '<svg class="spark"' "$p8" >/dev/null || charts=false
    else
        grep '<svg class="spark"' "$p8" >/dev/null && charts=false
    fi
done
if $charts; then
    printcount "ok" "- updated cards keep their graph setting"
else
    printcount "not ok" "- updated cards keep their graph setting"
    cat "$output"
fi

rm -rf "$output" "$modern" "$modern.dark" "$log" "$html"
