#! /bin/sh
# Test a short fastrm input line at the end of its 32 KiB QIO buffer.

srcdir=${C_TAP_SOURCE:-.}
. "$srcdir/tap/libtap.sh"
plan 6

fastrm=${FASTRM:-${C_TAP_BUILD:-..}/../expire/fastrm}
dirs='. expire tests/expire'
for dir in $dirs; do
    if [ -r "$dir/fastrm-short.t" ]; then
        cd "$dir" || bail "cannot change to $dir"
        break
    fi
done
test -x "$fastrm" || bail "cannot find fastrm"

tmpdir=${TMPDIR:-/tmp}
tmpdir=${tmpdir%/}
work=$(mktemp -d "$tmpdir/fastrm-short.XXXXXXXX") \
    || bail "mktemp failed"
trap 'rm -rf "$work"; finish' 0
base="$work/spool"
mkdir -p "$base/dd" || bail "mkdir failed"
: >"$base/dd/f1"
: >"$base/dd/keep"
: >"$base/x"

# The first line sets the directory prefix to "dd".  Filler entries bring
# the input to 32 KiB, and the final one-character path puts its terminating
# null at the last byte of QIO's buffer.  Reading line[2] then crosses the
# allocation boundary under AddressSanitizer.
perl -e '
    my $size = 32 * 1024;
    my $first = "dd/f1\n";
    my $last = "x\n";
    my $out = $first;
    my $room = $size - length($first) - length($last);
    my $i = 0;
    while ($room > 0) {
        my $n = $room >= 209 ? 200 : $room - 4;
        my $name = substr(sprintf("g%04d", $i++) . ("a" x 200), 0, $n);
        $out .= "dd/$name\n";
        $room -= $n + 4;
    }
    print $out, $last;
' >"$work/input" || bail "cannot create input"

size=$(wc -c <"$work/input" | tr -cd '0-9')
last=$(tail -c 2 "$work/input")
valid_input() {
    test "$size" = 32768 && test "$last" = x
}
ok "input ends with the short line at 32 KiB" valid_input

"$fastrm" "$base" <"$work/input" >"$work/out" 2>"$work/err"
status=$?
if [ "$status" -ne 0 ]; then
    sed 's/^/# /' "$work/err" >&2
fi
ok "fastrm exits successfully" test "$status" -eq 0

no_address_error() {
    if grep -q 'AddressSanitizer' "$work/err"; then
        grep -E 'ERROR: AddressSanitizer|#[0-9]+ .* in (process_line|main) ' \
            "$work/err" | head -4 | cut -c1-200 | sed 's/^/# /' >&2
        return 1
    fi
    return 0
}
ok "fastrm stays within the input buffer" no_address_error
ok "fastrm removes dd/f1" test ! -e "$base/dd/f1"
ok "fastrm removes the short path" test ! -e "$base/x"
ok "fastrm keeps an unlisted file" test -e "$base/dd/keep"
