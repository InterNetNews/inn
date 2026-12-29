#! /bin/sh
# Check that keys in the default GnuPG keyring do not count for pgpverify and
# perl-nocem when INN has a keyring of its own.

srcdir=${C_TAP_SOURCE:-.}
. "$srcdir/tap/libtap.sh"

gpg=$(command -v gpg) || skip_all "gpg not found"

work=$(mktemp -d "${TMPDIR:-/tmp}/gpgring.XXXXXX") || bail "mktemp failed"
cleanup() {
    GNUPGHOME="$work/keys" gpgconf --kill all 2>/dev/null
    rm -rf "$work"
}
trap cleanup 0
export work gpg
mkdir -p "$work/INN" "$work/Sys" "$work/etc/pgp" "$work/tmp" || bail "mkdir"
mkdir -m 700 "$work/keys" "$work/default" || bail "mkdir failed"

# The keys: "ours" is in the keyrings of INN, "other" only in the default one.
GNUPGHOME="$work/keys"
export GNUPGHOME
for name in ours other; do
    "$gpg" --batch --quiet --passphrase '' --quick-generate-key \
        "$name@example.com" ed25519 sign never 2>/dev/null \
        || skip_all "gpg cannot generate a test key"
done
"$gpg" --batch --export ours@example.com >"$work/etc/pgp/pubring.gpg"
cp "$work/etc/pgp/pubring.gpg" "$work/etc/pgp/ncmring.gpg"
"$gpg" --batch --export other@example.com \
    | GNUPGHOME="$work/default" "$gpg" --batch --quiet --import 2>/dev/null \
    || bail "cannot fill the default keyring"
plan 5
trap 'cleanup; finish' 0

cat >"$work/INN/Config.pm" <<'PERL'
package INN::Config;
our $gpg = $ENV{gpg};
our $gpgv = '';
our $gpg_has_allow_weak_digest_algos_flag = 0;
our $newsetc = our $pathetc = "$ENV{work}/etc";
our $pathbin = our $newsbin = "$ENV{work}/bin";
our $pathtmp = our $pathlog = our $pathrun = "$ENV{work}/tmp";
our $peertimeout = 3600;
our $syslog_facility = 'news';
our $version = 'INN 2.8.0';
1;
PERL
# Without Sys::Syslog, perl-nocem writes to its own log file.
echo 'die "no syslog in this test";' >"$work/Sys/Syslog.pm"
printf 'ours@example.com:spam\nother@example.com:spam\n' \
    >"$work/etc/nocem.ctl"
echo 'sub local_want_cancel_id { return 0; }' >"$work/local"

# Write a control message signed with the given key.
control_message() {
    headers=Subject,Control,Message-ID,Date,From,Sender
    {
        echo "Subject: cmsg newgroup example.test"
        echo "Control: newgroup example.test"
        echo "Message-ID: <control@example.com>"
        echo "Date: Mon, 28 Dec 2026 00:00:00 +0000"
        echo "From: $1@example.com"
        echo "Sender: $1@example.com"
    } >"$work/headers"
    {
        echo "X-Signed-Headers: $headers"
        cat "$work/headers"
        printf '\nA test newsgroup.\n'
    } >"$work/signed"
    {
        cat "$work/headers"
        "$gpg" --batch --armor --detach-sign --local-user "$1@example.com" \
            --output - "$work/signed" | perl -ne '
                $in = 1, next if /^$/;
                last if /^-----END/;
                print "\t$_" if $in;
            ' >"$work/signature"
        echo "X-PGP-Sig: GnuPG $headers"
        cat "$work/signature"
        printf '\nA test newsgroup.\n'
    } >"$work/control"
}

verify_control() {
    control_message "$1"
    GNUPGHOME="$work/default" perl -I"$work" -MINN::Config \
        "$srcdir/../control/pgpverify.in" <"$work/control" \
        >"$work/output" 2>&1
}

# Pass a notice signed with the given key to perl-nocem and look for a line
# in its log.
notice_logs() {
    cat >"$work/notice" <<NOTICE
@@BEGIN NCM HEADERS
Version: 0.93
Issuer: $1@example.com
Type: spam
Action: hide
Notice-ID: test
@@BEGIN NCM BODY
<spam@example.com>	example.test
@@END NCM BODY
NOTICE
    {
        printf 'From: %s@example.com\nMessage-ID: <notice@example.com>\n' "$1"
        printf 'Subject: @@NCM notice\n\n'
        "$gpg" --batch --clearsign --local-user "$1@example.com" \
            --output - "$work/notice"
    } >"$work/article"
    rm -f "$work/tmp/perl-nocem.log"
    echo "$work/article" | GNUPGHOME="$work/default" perl -I"$work" \
        -MINN::Config "$srcdir/../control/perl-nocem.in" -l -i "$work/local"
    grep "$2" "$work/tmp/perl-nocem.log" >/dev/null
}

ok "pgpverify accepts a key of the INN keyring" verify_control ours
verify_control other
ok "pgpverify refuses a key of the default keyring" test "$?" -eq 2
ok "perl-nocem accepts a key of the INN keyring" \
    notice_logs ours 'processed notice'
ok "perl-nocem refuses a key of the default keyring" \
    notice_logs other 'not in keyring'

# A directory without pubring.gpg, for instance made for perl-nocem only,
# does not hide the keys for control messages in the default keyring.
rm "$work/etc/pgp/pubring.gpg"
ok "pgpverify uses the default keyring without pubring.gpg" \
    verify_control other
