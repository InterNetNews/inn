#! /bin/sh
# Exercise news2mail with a local mailer and a private log.

. "${C_TAP_SOURCE:-.}/tap/libtap.sh"
plan 36

srcdir=${C_TAP_SOURCE:-.}
root=$(cd "$srcdir/.." && pwd) || bail "cannot find source tree"
news2mail="$root/backends/news2mail.in"
test -r "$news2mail" || bail "cannot find news2mail.in"
perl=$(command -v perl) || skip_all "perl not found"
work=$(mktemp -d "${TMPDIR:-/tmp}/news2mail.XXXXXXXX") \
    || bail "mktemp failed"
trap 'rm -rf "$work"; finish' 0
mkdir -p "$work/Sys" "$work/etc" "$work/bin" "$work/sm dir" \
    "$work/lib1/INN" "$work/lib2/INN" \
    || bail "cannot create test directories"

# Capture log messages locally.  Only the format expands %m.
cat >"$work/Sys/Syslog.pm" <<'PERL'
package Sys::Syslog;
use Exporter 'import';
our @EXPORT = qw(openlog syslog);
our $VERSION = 0.36;
sub openlog { }
sub syslog {
    my ($level, $format, @args) = @_;
    my $error = $!{ENOENT} ? 'file not found' : 'other error';
    $format =~ s/%m/$error/g;
    open(my $out, '>>', 'log') or die "open log: $!";
    print {$out} "$level ", sprintf($format, @args), "\n";
    close($out) or die "close log: $!";
}
1;
PERL

# A test INN::Config: pathbin is the second argument, where sm is found.
write_config() {
    cat >"$1/INN/Config.pm" <<EOF
package INN::Config;
alarm 15;
\$SIG{PIPE} = 'DEFAULT';
our \$pathetc = '$work/etc';
our \$pathbin = '$2';
our \$mta = '$work/bin/mta -oi -oem %s';
our \$newsuser = 'news';
our \$pathhost = 'news.example.com';
our \$syslog_facility = 'news';
1;
EOF
}
write_config "$work/lib1" "$work/bin"
write_config "$work/lib2" "$work/sm dir"
echo 'list-a a@example.test news%m@example.test' >"$work/etc/news2mail.cf"

# sm records its arguments, one per line, and prints an article.
cat >"$work/bin/sm" <<EOF
#! /bin/sh
printf '%s\n' "\$@" >"$work/sm.args"
printf 'Subject: %s\n' "\$2"
if test "\$2" = '@0108@'; then
    printf '\nPartial article.\n'
    exit 1
fi
cat <<'ARTICLE'
Path: news.example.com!not-for-mail
From: Test <test@example.com>
Newsgroups: example.test
Message-ID: <news2mail-test@example.com>
X-Test: dropped

Body line.
ARTICLE
# Exceed the pipe capacity so a mailer closing its input breaks the write.
if test "\$2" = '@0112@'; then
    "$perl" -e 'print "x" x 1024, "\n" for 1 .. 1024'
fi
EOF
chmod 755 "$work/bin/sm"
cp "$work/bin/sm" "$work/sm dir/sm"

# The MTA records its arguments and the message; nothing is delivered.
cat >"$work/bin/mta" <<EOF
#! /bin/sh
printf '%s\n' "\$@" >"$work/mta.args"
if test -f "$work/close-input"; then
    read -r status <"$work/close-input"
    rm "$work/close-input"
    exec <&-
    exit "\$status"
fi
cat >"$work/mail"
grep '^Subject:' "$work/mail" >>"$work/attempts"
if grep -q '^Subject: @0109@$' "$work/mail"; then
    exit 75
fi
if grep -q '^Subject: @0111@$' "$work/mail"; then
    # Some shells catch SIGTERM and exit with status 143.
    kill -KILL \$\$
fi
EOF
chmod 755 "$work/bin/mta"

run_news2mail() {
    config=$1
    shift
    rm -f "$work/log" "$work/attempts" "$work/sm.args" \
        "$work/mta.args" "$work/mail"
    printf '%s\n' "$@" \
        | (cd "$work" && "$perl" -I. -I"$config" -MINN::Config "$news2mail") \
            >"$work/out" 2>&1
}

sm_received() {
    actual=$(tr '\n' ' ' <"$work/sm.args" 2>/dev/null)
    if test "$actual" = "$1 "; then
        return 0
    fi
    diag "sm got: $actual"
    return 1
}

mail_is_correct() {
    grep -q '^To: a@example.test$' "$work/mail" \
        && grep -q '^X-Newsgroups: example.test$' "$work/mail" \
        && grep -q '^Body line.$' "$work/mail" \
        && ! grep -q '^X-Test:' "$work/mail"
}

ok "news2mail exits successfully" \
    run_news2mail "$work/lib1" '@0101@ list-a'
ok "sm receives the query option and token" sm_received '-q @0101@'
ok "news2mail sends the filtered article" mail_is_correct

token="@0102@;:>$work/shell-ran"
run_news2mail "$work/lib1" "$token list-a"
ok "storage token does not invoke a shell" test ! -e "$work/shell-ran"
ok "sm receives a storage token unchanged" sm_received "-q $token"

ok "news2mail handles a space in pathbin" \
    run_news2mail "$work/lib2" '@0103@ list-a'
ok "news2mail retrieves the article through that path" \
    grep -q '^Body line.$' "$work/mail"

ok "accept a mix of known and unknown lists" \
    run_news2mail "$work/lib1" '@0104@ list-a missing-%m other'
ok "deliver to the known list" mail_is_correct
ok "log the configured sender literally" grep -Fxq \
    'debug List=list-a, To=<a@example.test>, From=<news%m@example.test>' \
    "$work/log"
ok "log the mailer command literally" grep -Fq \
    ' -fnews%m@example.test ' "$work/log"
ok "log the channel line literally" grep -Fxq \
    'info @0104@ list-a missing-%m other' "$work/log"
ok "name the skipped lists" grep -Fxq \
    'info skipping list(s): missing-%m other' "$work/log"
ok "ignore an unknown list" run_news2mail "$work/lib1" '@0105@ missing-%m'
ok "name an unknown list literally" grep -Fxq \
    'notice unknown list(s): missing-%m' "$work/log"

# A missing command must not hide failures for later articles.
mv "$work/bin/sm" "$work/bin/saved" || bail "cannot move sm"
ok_program "fail at EOF if sm cannot start" 1 '' \
    run_news2mail "$work/lib1" '@0106@ list-a' '@1106@ list-a'
ok "log failure to start sm" grep -Fxq \
    "err $work/bin/sm -q @0106@ failed: file not found" "$work/log"
ok "report the next failed retrieval" grep -Fxq \
    "err $work/bin/sm -q @1106@ failed: file not found" "$work/log"
ok "do not start the mailer without sm" test ! -e "$work/mta.args"
mv "$work/bin/saved" "$work/bin/sm" || bail "cannot restore sm"
mv "$work/bin/mta" "$work/bin/saved" || bail "cannot move mta"
ok_program "fail at EOF if the mailer cannot start" 1 '' \
    run_news2mail "$work/lib1" '@0107@ list-a' '@1107@ list-a'
ok "log failure to start the mailer" grep -Fq \
    "err @0107@ | $work/bin/mta " "$work/log"
ok "report the next failed submission" grep -Fq \
    "err @1107@ | $work/bin/mta " "$work/log"
ok "include the failed command and diagnostic" grep -Fq \
    'a@example.test failed: file not found' "$work/log"
mv "$work/bin/saved" "$work/bin/mta" || bail "cannot restore mta"

# A failed retrieval must not send a partial message to the mailer.
ok_program "fail if sm exits unsuccessfully" 1 '' \
    run_news2mail "$work/lib1" '@0108@ list-a'
ok "log the token and sm exit status" grep -Fxq \
    "err $work/bin/sm -q @0108@ exited with status 1" "$work/log"
ok "do not start the mailer on a failed retrieval" test ! -e "$work/mta.args"

# Continue with the next article, but remember the failure at EOF.
ok_program "report a mailer failure even after a later success" 1 '' \
    run_news2mail "$work/lib1" '@0109@ list-a' '@0110@ list-a'
ok "log the token and mailer exit status" grep -Eq \
    '^err @0109@ .*mta .*exited with status 75$' "$work/log"
ok_program "attempt each message once in order" 0 'Subject: @0109@
Subject: @0110@' cat "$work/attempts"

ok_program "fail if a signal kills the mailer" 1 '' \
    run_news2mail "$work/lib1" '@0111@ list-a'
ok "log the signal that killed the mailer" grep -Eq \
    '^err @0111@ .*mta .*killed by signal [1-9][0-9]*$' "$work/log"

# Have just the first mailer close its input without reading.  Even a
# successful exit must not hide the write failure or end the channel.
echo 0 >"$work/close-input"
ok_program "report a broken pipe even if the mailer exits successfully" 1 '' \
    run_news2mail "$work/lib1" '@0112@ list-a' '@0113@ list-a'
ok "log the failed write" grep -Eq \
    '^err @0112@ .*mta .*(write|close) failed: .+' "$work/log"
ok_program "deliver the next article after a broken pipe" 0 \
    'Subject: @0113@' cat "$work/attempts"

echo 75 >"$work/close-input"
ok_program "report a mailer that fails before reading" 1 '' \
    run_news2mail "$work/lib1" '@0112@ list-a'
ok "prefer the mailer exit status to the broken pipe" grep -Eq \
    '^err @0112@ .*mta .*exited with status 75$' "$work/log"
