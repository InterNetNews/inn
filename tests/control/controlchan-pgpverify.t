#! /bin/sh
# Check that controlchan invokes sm and pgpverify without a shell.

srcdir=${C_TAP_SOURCE:-.}
. "$srcdir/tap/libtap.sh"
controlchan=${CONTROLCHAN:-$srcdir/../control/controlchan.in}

if ! perl -MMIME::Parser -e 1 2>/dev/null; then
    skip_all "MIME::Parser not found"
    exit 0
fi

plan 21

work=$(mktemp -d "${TMPDIR:-/tmp}/controlchan.XXXXXXXX") \
    || bail "mktemp failed"
trap 'rm -rf "$work"; finish' EXIT
work=$(cd "$work" && pwd -P) || bail "cannot resolve temporary directory"
export work

mkdir -p "$work/lib/INN/Utils" "$work/control" "$work/tmp" \
    "$work/newsbin" "$work/news bin" || bail "mkdir failed"

cat >"$work/lib/INN/Config.pm" <<'PERL'
package INN::Config;
our $version = 'INN 2.8.0';
our $syslog_facility = 'news';
our $controlprogs = "$ENV{work}/control";
our $pathtmp = "$ENV{work}/tmp";
our $ctlfile = "$ENV{work}/control.ctl";
our $pgpverify = 'true';
our $newsbin = $ENV{test_newsbin};
our $most_logs = "$ENV{work}/logs";
our $locks = "$ENV{work}/locks";
our $pathbin = $newsbin;
our $newsmaster = 'newsmaster@example.com';
our $mta = '/bin/false';
1;
PERL

cat >"$work/lib/INN/Syslog.pm" <<'PERL'
package INN::Syslog;
use Exporter 'import';
our @EXPORT = qw(openlog syslog closelog);
sub openlog { return 1; }
sub syslog { return 1; }
sub closelog { return 1; }
package Sys::Syslog;
our $VERSION = 0.15;
sub setlogsock { return 1; }
1;
PERL

cat >"$work/lib/INN/Utils/Shlock.pm" <<'PERL'
package INN::Utils::Shlock;
sub releaselocks { return 1; }
1;
PERL

cat >"$work/control.ctl" <<'CTL'
foo:test@example.com:*:verify-testkey
CTL

cat >"$work/sm" <<'STUB'
#! /bin/sh
{
    printf '%s\n' "$#"
    printf '<%s>\n' "$1" "$2"
} >>"$work/$test_case.sm"
test "$2" != '@gone@' || exit 1
cat <<'ARTICLE'
Control: foo
From: test@example.com
Message-ID: <test@example.com>
Subject: Test control

body
ARTICLE
STUB

cat >"$work/pgpverify" <<'STUB'
#! /bin/sh
{
    printf '%s\n' "$#"
    printf '<%s>\n' "$1"
} >"$work/$test_case.pgp"
cat >"$work/$test_case.article"
printf '%s\n' testkey
STUB

chmod +x "$work/sm" "$work/pgpverify" || bail "chmod failed"
cp "$work/sm" "$work/pgpverify" "$work/newsbin" || bail "copy failed"
cp "$work/sm" "$work/pgpverify" "$work/news bin" || bail "copy failed"

cat >"$work/file-article|" <<'ARTICLE'
Control: foo
From: test@example.com
Message-ID: <file@example.com>
Subject: Test file control

body
ARTICLE
cat >"$work/file-article" <<'STUB'
#! /bin/sh
touch "$work/file-command-ran"
STUB
chmod +x "$work/file-article" || bail "chmod failed"

run_with_timeout() {
    timeout=$1
    shift
    # The alarm remains active across exec and bounds all child waits.
    perl -e 'alarm shift; exec @ARGV or die "exec $ARGV[0]: $!\n"' \
        "$timeout" "$@"
}

run_controlchan() {
    test_case=$1
    test_newsbin=$2
    token=$3
    export test_case test_newsbin
    printf '%s%b' "$token" "${4- site <feed@example.com>\n}" \
        | run_with_timeout 30 perl -I"$work/lib" -MINN::Config \
            "$controlchan" -c \
            >"$work/$test_case.output" 2>&1
    status=$?
    if test "$status" -ne 0; then
        sed 's/^/# /' "$work/$test_case.output"
    fi
    return "$status"
}

check_sm_arguments() {
    test_case=$1
    token=$2
    {
        printf '%s\n' 2 '<-q>' "<$token>"
        printf '%s\n' 2 '<-q>' "<$token>"
    } >"$work/$test_case.expected-sm"
    cmp "$work/$test_case.expected-sm" "$work/$test_case.sm"
}

check_pgp_arguments() {
    test_case=$1
    {
        printf '%s\n' 1 '<--findid=testkey>'
    } >"$work/$test_case.expected-pgp"
    cmp "$work/$test_case.expected-pgp" "$work/$test_case.pgp"
}

check_article() {
    grep -Fxq 'Control: foo' "$work/$1.article"
}

hostile_token="@token;touch\${IFS}$work/shell-ran;@"
ok "metacharacter token is processed" \
    run_controlchan hostile "$work/newsbin" "$hostile_token"
ok "metacharacter token does not invoke a shell" test ! -e "$work/shell-ran"
ok "sm receives the metacharacter token literally" \
    check_sm_arguments hostile "$hostile_token"
ok "pgpverify receives one literal option" check_pgp_arguments hostile
ok "pgpverify receives the stored article" check_article hostile

file_token="$work/file-article|"
ok "metacharacter filename is processed" \
    run_controlchan file "$work/newsbin" "$file_token"
ok "metacharacter filename does not invoke a command" \
    test ! -e "$work/file-command-ran"
ok "file input does not run sm" test ! -e "$work/file.sm"
ok "pgpverify receives one option for file input" check_pgp_arguments file
ok "pgpverify receives the article from a literal filename" \
    check_article file

plain_token='@plain@'
ok "newsbin path containing a space is processed" \
    run_controlchan space "$work/news bin" "$plain_token"
ok "sm works from the newsbin path containing a space" \
    check_sm_arguments space "$plain_token"
ok "pgpverify works from the newsbin path containing a space" \
    check_pgp_arguments space
ok "pgpverify receives the article with a spaced newsbin path" \
    check_article space
ok "controlchan reports no execution error" \
    test ! -s "$work/space.output"

ok "process a token alone without a final newline" \
    run_controlchan token "$work/newsbin" "$plain_token" ''
ok "sm receives the complete final token" \
    check_sm_arguments token "$plain_token"

printf '%s' 'foo:test@example.com:*:verify-testkey' >"$work/control.ctl"
ok "read control.ctl without a final newline" \
    run_controlchan rule "$work/newsbin" "$plain_token"
ok "pgpverify receives the complete final key name" check_pgp_arguments rule

run_controlchan gone "$work/newsbin" '@gone@' \
    ' site <gone@example.com>\n@plain@ site <feed@example.com>\n' >/dev/null
ok "controlchan fails if it cannot read an article" test "$?" -eq 1
ok "the article after the missing one is processed" check_article gone
