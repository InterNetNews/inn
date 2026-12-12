#! /bin/sh
# Test that tinyleaf ends the session after an overlong command line.

srcdir=${C_TAP_SOURCE:-.}
. "$srcdir/tap/libtap.sh"
plan 2

tinyleaf=${TINYLEAF:-${C_TAP_BUILD:-..}/../innd/tinyleaf}
dirs='. innd tests/innd'
for dir in $dirs; do
    if [ -r "$dir/tinyleaf-long.t" ]; then
        cd "$dir" || bail "cannot change to $dir"
        break
    fi
done
test -x "$tinyleaf" || bail "cannot find tinyleaf"

tmpdir=${TMPDIR:-/tmp}
tmpdir=${tmpdir%/}
work=$(mktemp -d "$tmpdir/tinyleaf-long.XXXXXXXX") \
    || bail "mktemp failed"
trap 'rm -rf "$work"; finish' 0
mkdir "$work/spool" || bail "mkdir failed"

# Feed tinyleaf more than its 1 MiB input buffer with no newline.  The Perl
# parent bounds the child portably and tolerates EPIPE when the corrected
# child closes the pipe.
perl - "$tinyleaf" "$work/spool" >"$work/out" 2>"$work/err" <<'PERL'
use strict;
use warnings;
use Errno qw(EPIPE);
use POSIX qw(:sys_wait_h);

my ($tinyleaf, $spool) = @ARGV;
pipe(my $reader, my $writer) or die "pipe: $!";
my $pid = fork();
defined($pid) or die "fork: $!";
if ($pid == 0) {
    close($writer) or die "close writer: $!";
    open(STDIN, "<&", $reader) or die "dup stdin: $!";
    exec {$tinyleaf} $tinyleaf, $spool;
    die "exec $tinyleaf: $!";
}
close($reader) or die "close reader: $!";

local $SIG{PIPE} = "IGNORE";
local $SIG{ALRM} = sub {
    kill("TERM", $pid);
    waitpid($pid, 0);
    exit 124;
};
alarm(5);
my $input = "a" x (1024 * 1024 + 16);
while (length($input) > 0) {
    my $written = syswrite($writer, $input);
    if (!defined($written)) {
        last if $! == EPIPE;
        die "write: $!";
    }
    substr($input, 0, $written, "");
}
close($writer);
waitpid($pid, 0) == $pid or die "waitpid: $!";
my $status = $?;
alarm(0);
exit(WIFEXITED($status) ? WEXITSTATUS($status) : 125);
PERL
status=$?

if [ "$status" -ne 0 ]; then
    sed 's/^/# /' "$work/err" >&2
fi
ok "tinyleaf exits after an overlong line" test "$status" -eq 0
ok "tinyleaf sends its banner" grep -q '^20[01] ' "$work/out"
