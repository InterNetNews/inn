#! /bin/sh
# Exercise mailpost with a private database, log and delivery commands.

. "${C_TAP_SOURCE:-.}/tap/libtap.sh"
src=$(cd "${C_TAP_SOURCE:-.}/.." && pwd) || bail "cannot find source tree"
build=$(cd "${C_TAP_BUILD:-.}/.." && pwd) || bail "cannot find build tree"
perl=${PERL:-perl}
"$perl" -MAnyDBM_File -e 1 2>/dev/null || skip_all "no Perl DBM support"
plan 13

work=$(mktemp -d "${TMPDIR:-/tmp}/mailpost.XXXXXXXX") || bail "mktemp failed"
trap 'rm -rf "$work"; finish' 0
mkdir -p "$work/INN/Utils" "$work/Sys" || bail "cannot create module directories"
cp "$src/perl/INN/Utils/Shlock.pm.in" "$work/INN/Utils/Shlock.pm" \
    || bail "cannot copy Shlock.pm"
export build

cat >"$work/INN/Config.pm" <<'PERL'
package INN::Config;
alarm 15;
our $VERSION = 'test';
our $newsbin = "$ENV{build}/backends";
our $fromhost = 'mail.example.invalid';
our $newsmaster = 'news';
our $pathdb = '.';
our $pathtmp = '.';
our $syslog_facility = 'news';
our $inews = './post';
our $mta = './mail %s';
1;
PERL

# Sys::Syslog expands %m in the format even without arguments.
cat >"$work/Sys/Syslog.pm" <<'PERL'
package Sys::Syslog;
use Exporter 'import';
our @EXPORT = qw(openlog syslog);
our $VERSION = 0.36;
sub openlog { }
sub syslog {
    my ($level, $format, @args) = @_;
    $format =~ s/%m/system error/g;
    open(my $out, '>>', 'log') or die "open log: $!";
    print {$out} "$level ", sprintf($format, @args), "\n";
    close($out) or die "close log: $!";
}
1;
PERL

cat >"$work/post" <<'EOF'
#! /bin/sh
cat >>posted
EOF
cat >"$work/mail" <<'EOF'
#! /bin/sh
cat >>returned
EOF
chmod +x "$work/post" "$work/mail" || bail "chmod failed"

run_mailpost() {
    id=$1
    shift
    (
        cd "$work" || exit 1
        "$perl" -I. -MINN::Config "$src/frontends/mailpost.in" "$@" <<EOF
From: Reader <reader@example.invalid>
Subject: Test
Message-ID: <$id@example.invalid>

Article body.
EOF
    )
}

ok_program "post the first copy" 0 '' run_mailpost 'test-%m' example.one
ok_program "reject a duplicate" 1 '' run_mailpost 'test-%m' example.one
ok "log the literal Message-ID" grep -Fxq \
    'err Duplicate article <test-%m@example.invalid>.' "$work/log"

: >"$work/posted"
cat >"$work/fail" <<'EOF'
#! /bin/sh
cat >/dev/null
exit 1
EOF
chmod +x "$work/fail" || bail "chmod failed"
ok_program "report a silent output command failure" 1 '' \
    run_mailpost silent -o ./fail example.one
ok "log the exit code" grep -Fq 'exited with status 1' "$work/log"
ok "return the article to the newsmaster" \
    grep -Fxq 'Article body.' "$work/returned"
ok_program "a retry still counts as a duplicate" 1 '' \
    run_mailpost silent example.one
ok "do not submit the retry" test ! -s "$work/posted"

# With -c the parent exits before the child submits the article.  The
# temporary file stays in place until the output command has finished.
posted_groups() {
    (
        cd "$work" || exit 1
        "$perl" -e 'alarm 15; while (my @files = glob "mailpost.*") {
            select undef, undef, undef, 0.05;
        }' || exit 1
        grep '^Newsgroups:' posted
    )
}

ok_program "queue the first copy" 0 '' run_mailpost cross -c 1 example.one
ok_program "accept a copy for the same group" 0 '' \
    run_mailpost cross -c 1 example.one
ok_program "submit only once" 0 'Newsgroups: example.one' posted_groups

: >"$work/posted"
ok_program "accept a copy adding a group" 0 '' \
    run_mailpost cross -c 1 example.two
ok_program "include both groups" 0 'Newsgroups: example.one,example.two' \
    posted_groups
