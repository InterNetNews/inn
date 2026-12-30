#! /bin/sh
# Check the last line of send-uucp.cf and innfeed batch files.

srcdir=${C_TAP_SOURCE:-.}
. "$srcdir/tap/libtap.sh"
plan 4

work=$(mktemp -d "${TMPDIR:-/tmp}/batch-files.XXXXXXXX") \
    || bail "mktemp failed"
trap 'rm -rf "$work"; finish' 0
work=$(cd "$work" && pwd -P) || bail "cannot resolve temporary directory"
export work
mkdir -p "$work/INN/Utils" "$work/Sys" || bail "mkdir failed"

cat >"$work/INN/Config.pm" <<'PERL'
package INN::Config;
our $version = 'INN 2.8.0';
our $pathetc = our $batch = our $locks = our $newsbin = $ENV{work};
our $pathspool = our $pathtmp = our $patharticles = $ENV{work};
our $pathoutgoing = $ENV{work};
our $gzip = our $sort = '';
# Always run the scheduled batch at 18:00.
*CORE::GLOBAL::localtime = sub { return (0, 0, 18) };
alarm 15;
1;
PERL
echo 'die "no syslog in this test";' >"$work/Sys/Syslog.pm"
cat >"$work/INN/Utils/Shlock.pm" <<'PERL'
package INN::Utils::Shlock;
sub lock { return 1 }
sub unlock { return 1 }
sub releaselocks { return 1 }
1;
PERL

# Empty batches are flushed without invoking batcher or uux.
cat >"$work/ctlinnd" <<'SH'
#! /bin/sh
echo "$4" >>"$work/flushed"
SH
chmod +x "$work/ctlinnd" || bail "chmod failed"
: >"$work/first"
: >"$work/last"
printf 'first none 1000 18\nlast none 1000 18' >"$work/send-uucp.cf"
perl -I"$work" -MINN::Config "$srcdir/../backends/send-uucp.in" \
    || bail "send-uucp failed"
ok "schedule the first site" grep -qx first "$work/flushed"
ok "keep the last digit of the batch hour" grep -qx last "$work/flushed"

printf '@01@ <one@example.org> first\n@02@ <two@example.org> last' \
    >"$work/input"
perl -I"$work" -MINN::Config "$srcdir/../innfeed/procbatch.in" "$work/input" \
    || bail "procbatch failed"
ok "write the first peer's batch" \
    grep -Fxq '@01@ <one@example.org>' "$work/first.tmp"
ok "keep the last peer name" \
    grep -Fxq '@02@ <two@example.org>' "$work/last.tmp"
