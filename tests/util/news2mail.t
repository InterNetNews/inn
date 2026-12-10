#! /bin/sh
# Exercise news2mail argument handling without delivering mail.

. "${C_TAP_SOURCE:-.}/tap/libtap.sh"
plan 7

srcdir=${C_TAP_SOURCE:-.}
root=$(cd "$srcdir/.." && pwd) || bail "cannot find source tree"
news2mail="$root/backends/news2mail.in"
test -r "$news2mail" || bail "cannot find news2mail.in"
perl=$(command -v perl) || skip_all "perl not found"
work=$(mktemp -d "${TMPDIR:-/tmp}/news2mail.XXXXXXXX") \
    || bail "mktemp failed"
trap 'rm -rf "$work"; finish' 0
mkdir -p "$work/etc" "$work/bin" "$work/sm dir" \
    "$work/lib1/INN" "$work/lib2/INN" \
    || bail "cannot create test directories"

# A test INN::Config: pathbin is the second argument, where sm is found.
write_config() {
    cat >"$1/INN/Config.pm" <<EOF
package INN::Config;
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
echo 'list-a a@example.test news@example.test' >"$work/etc/news2mail.cf"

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
    rm -f "$work/sm.args" "$work/mta.args" "$work/mail"
    printf '%s\n' "$2" \
        | (cd "$work" && "$perl" -I"$1" -MINN::Config "$news2mail") \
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
