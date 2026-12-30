#! /bin/sh
# Check an unterminated continuation and the last answer to cnfsheadconf -w.

srcdir=${C_TAP_SOURCE:-.}
. "$srcdir/tap/libtap.sh"
plan 2

work=$(mktemp -d "${TMPDIR:-/tmp}/cnfsheadconf.XXXXXXXX") \
    || bail "mktemp failed"
trap 'rm -rf "$work"; finish' 0
export work
mkdir "$work/INN" || bail "mkdir failed"
cat >"$work/INN/Config.pm" <<'PERL'
package INN::Config;
our $pathetc = $ENV{work};
alarm 15;
1;
PERL

# An unknown directive makes the complete joined line visible in the log.
printf 'cycbuff:BUF:%s/buffer:1024\n' "$work" >"$work/cycbuff.conf"
printf 'unknown:\\\n    value' >>"$work/cycbuff.conf"
: >"$work/storage.conf"

# Only the current buffer flag should change in this temporary CNFS header.
header() {
    perl -e '
        print pack("a8 a16 a64 a16 a16 a16 a16 a16 a16 a8",
                   "CBuf3", "BUF", "buffer", "0000000000100000",
                   "0000000000010000", "0000000060000000",
                   "0000000000000002", "META", "0000000000000001", shift);
    ' "$1"
}
header FALSE >"$work/buffer"
header TRUE >"$work/expected"
printf '\n\n\n\n\n\nTRUE' \
    | perl -I"$work" -MINN::Config "$srcdir/../frontends/cnfsheadconf.in" \
        -w -c BUF >"$work/out" 2>"$work/err" || bail "cnfsheadconf failed"
ok "report the complete continued line" \
    grep -Fq 'Unknown config line "unknown:value"' "$work/err"
ok "accept the last answer without a newline" \
    cmp "$work/expected" "$work/buffer"
