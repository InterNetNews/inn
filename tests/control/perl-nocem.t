#! /bin/sh
# Check the last line of nocem.ctl and the last article on standard input.

srcdir=${C_TAP_SOURCE:-.}
. "$srcdir/tap/libtap.sh"
plan 5

work=$(mktemp -d "${TMPDIR:-/tmp}/perl-nocem.XXXXXXXX") || bail "mktemp failed"
trap 'rm -rf "$work"; finish' 0
export work
mkdir "$work/INN" "$work/Sys" || bail "mkdir failed"
cat >"$work/INN/Config.pm" <<'PERL'
package INN::Config;
our $pathetc = our $pathbin = our $newsbin = $ENV{work};
our $pathlog = our $pathtmp = our $pathrun = $ENV{work};
our $peertimeout = 3600;
our $syslog_facility = 'news';
our $gpg = '';
our $gpgv = "$ENV{work}/gpgv";
our $gpg_has_allow_weak_digest_algos_flag = 0;
alarm 15;
1;
PERL
echo 'die "no syslog in this test";' >"$work/Sys/Syslog.pm"

# Only wanted notices reach the verifier.  Record the call and stop there.
cat >"$work/gpgv" <<'SH'
#! /bin/sh
: >"$work/checked"
exit 1
SH
cat >"$work/sm" <<'SH'
#! /bin/sh
test "$1" = -q && test "$2" = '@0123@' || exit 1
cat "$work/article"
SH
chmod +x "$work/gpgv" "$work/sm" || bail "chmod failed"

cat >"$work/article" <<'ARTICLE'
Subject: @@NCM notice
Message-ID: <notice@example.org>

-----BEGIN PGP SIGNED MESSAGE-----

@@BEGIN NCM HEADERS
Version: 0.93
Issuer: nocem@example.org
Type: spam
Action: hide
Notice-ID: test
@@BEGIN NCM BODY
@@END NCM BODY
ARTICLE

run_nocem() {
    rm -f "$work/checked"
    perl -I"$work" -MINN::Config "$srcdir/../control/perl-nocem.in" \
        -l -k '' <"$work/input" || bail "perl-nocem failed"
}

printf '%s\n' "$work/article" >"$work/input"
printf 'nocem@example.org:spam\n' >"$work/nocem.ctl"
run_nocem
ok "read a newline-terminated entry and file name" test -f "$work/checked"

printf 'nocem@example.org:other\n' >"$work/nocem.ctl"
run_nocem
ok "skip an unwanted type" test ! -f "$work/checked"

printf 'nocem@example.org:spam' >"$work/nocem.ctl"
run_nocem
ok "keep the last type without a newline" test -f "$work/checked"

printf 'nocem@example.org:spam\n' >"$work/nocem.ctl"
printf '%s' "$work/article" >"$work/input"
run_nocem
ok "keep the last file name without a newline" test -f "$work/checked"

printf '@0123@' >"$work/input"
run_nocem
ok "keep the last storage token without a newline" test -f "$work/checked"
