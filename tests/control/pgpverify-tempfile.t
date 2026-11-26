#! /bin/sh
# Check the temporary files passed to the verifier and failure diagnostics.

srcdir=${C_TAP_SOURCE:-.}
. "$srcdir/tap/libtap.sh"
plan 19

work=$(mktemp -d "${TMPDIR:-/tmp}/pgpverify.XXXXXXXX") || bail "mktemp failed"
trap 'rm -rf "$work"; finish' EXIT
work=$(cd "$work" && pwd -P) || bail "cannot resolve temporary directory"
export work
mkdir "$work/INN" "$work/configured" "$work/standalone" || bail "mkdir failed"

# Exercise the verification directory under the usual shared /tmp permissions.
chmod 1777 "$work/configured" "$work/standalone" || bail "chmod failed"

cat >"$work/INN/Config.pm" <<'PERL'
package INN::Config;
our $pathtmp = $ENV{test_pathtmp};
our $gpgv = "$ENV{work}/gpgv";
1;
PERL
sed '/^# End of configuration section/i\
$tmpdir = "$ENV{work}/standalone"; $syslog_method = "";
' "$srcdir/../control/pgpverify.in" >"$work/pgpverify" || bail "copy failed"

# Record the filenames and permissions while the verifier has access to them.
cat >"$work/gpgv" <<'STUB'
#! /bin/sh
exec perl -MFile::Basename=dirname -e '
    open(my $seen, ">", "$ENV{work}/seen") or die $!;
    for my $path (@ARGV[-2, -1]) {
        my @st = stat($path) or die "$path: $!";
        printf {$seen} "%s\n%04o\n", $path, $st[2] & 07777;
    }
    my $dir = dirname($ARGV[-1]);
    my @st = stat($dir) or die "$dir: $!";
    printf {$seen} "%04o\n", $st[2] & 07777;
    print "[GNUPG:] $ENV{test_signature} 1234 example\n";
' -- "$@"
STUB
chmod +x "$work/gpgv" || bail "chmod failed"
cat >"$work/article" <<'ARTICLE'
Control: newgroup example.test
Subject: test
Message-ID: <test@example.com>
Date: Mon, 23 Nov 2026 00:00:00 +0000
From: test@example.com
Sender: test@example.com
X-PGP-Sig: 2.6.2 Subject,Control,Message-ID,Date,From,Sender
	AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA
	AAAAAAAA==
	=AAAA

example.test	A test newsgroup.
ARTICLE

verify() {
    perl -I"$work" -MINN::Config "$work/pgpverify" <"$work/article" \
        >"$work/output" 2>&1
}

read_seen() {
    {
        read -r signature
        read -r signature_mode
        read -r data
        read -r data_mode
        read -r dir_mode
    } <"$work/seen"
    directory=${data%/*}
}

no_syslog_error() {
    ! grep -F "trying to use Perl's syslog" "$work/output" >/dev/null
}

test_pathtmp="$work/configured"
test_signature=GOODSIG
export test_pathtmp test_signature
ok "good signature" verify
read_seen
ok "verification directory is under pathtmp" \
    test "${directory%/*}" = "$test_pathtmp"
ok "verification directory has mode 0700" test "$dir_mode" = 0700
ok "PGP can find the data by dropping .asc" test "$signature" = "$data.asc"
ok "both files have mode 0600" test "$signature_mode:$data_mode" = 0600:0600
first_dir=$directory
ok "second verification succeeds" verify
read_seen
ok "each verification gets its own directory" test "$directory" != "$first_dir"
ok "good signature leaves pathtmp empty" rmdir "$test_pathtmp"

test_pathtmp=
test_signature=BADSIG
verify
ok "bad signature" test "$?" -eq 3
read_seen
ok "standalone verification uses tmpdir" \
    test "${directory%/*}" = "$work/standalone"
ok "standalone verification directory has mode 0700" test "$dir_mode" = 0700
ok "bad signature leaves tmpdir empty" rmdir "$work/standalone"

# File::Temp includes a newline in its exception. The message-ID continuation
# should immediately follow the error, including when syslog is disabled.
mkdir -p "$work/standalone" || bail "mkdir failed"
test_pathtmp="$work/missing"
verify
ok "missing pathtmp fails verification" test "$?" -eq 255
ok "temporary-file error reports no syslog error" no_syslog_error
ok "temporary-file error followed by the message ID" perl -0777 -ne '
    my $context = q{... while processing <test@example.com>};
    exit !/Unable to create [^\n]+\n\Q$context\E/;
' "$work/output"

# An executable with a missing interpreter passes the preliminary -x check
# and fails in open3, leaving a Perl exception for the logging path.
test_pathtmp="$work/configured"
mkdir -p "$test_pathtmp" || bail "mkdir failed"
echo "#!$work/no-interpreter" >"$work/gpgv"
verify
ok "verifier exec failure" test "$?" -eq 255
ok "exec failure reports no syslog error" no_syslog_error
ok "exec failure names the verifier" \
    grep -Fq "Execution of $work/gpgv failed" "$work/output"
ok "exec failure leaves pathtmp empty" rmdir "$test_pathtmp"
