#! /bin/sh
# Exercise news2mail argument handling without delivering mail.

. "${C_TAP_SOURCE:-.}/tap/libtap.sh"
plan 20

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
cat <<'ARTICLE'
Path: news.example.com!not-for-mail
From: Test <test@example.com>
Newsgroups: example.test
Subject: news2mail test
Message-ID: <news2mail-test@example.com>
X-Test: dropped

Body line.
ARTICLE
EOF
chmod 755 "$work/bin/sm"
cp "$work/bin/sm" "$work/sm dir/sm"

# The MTA records its arguments and the message; nothing is delivered.
cat >"$work/bin/mta" <<EOF
#! /bin/sh
printf '%s\n' "\$@" >"$work/mta.args"
cat >"$work/mail"
EOF
chmod 755 "$work/bin/mta"

run_news2mail() {
    rm -f "$work/log" "$work/sm.args" "$work/mta.args" "$work/mail"
    printf '%s\n' "$2" \
        | (cd "$work" && "$perl" -I. -I"$1" -MINN::Config "$news2mail") \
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

# Make each command fail to start in turn.
mv "$work/bin/sm" "$work/bin/saved" || bail "cannot move sm"
run_news2mail "$work/lib1" '@0106@ list-a'
ok "fail if sm cannot start" test "$?" -ne 0
ok "log failure to start sm" grep -Fxq \
    "err $work/bin/sm -q @0106@ failed: file not found" "$work/log"
mv "$work/bin/saved" "$work/bin/sm" || bail "cannot restore sm"
mv "$work/bin/mta" "$work/bin/saved" || bail "cannot move mta"
run_news2mail "$work/lib1" '@0107@ list-a'
ok "fail if the mailer cannot start" test "$?" -ne 0
ok "log failure to start the mailer" grep -Fq "err | $work/bin/mta " "$work/log"
ok "include the failed command and diagnostic" grep -Fq \
    'a@example.test failed: file not found' "$work/log"
