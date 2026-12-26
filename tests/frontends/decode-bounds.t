#! /bin/sh
#
# Bounds tests for the legacy decoder: valid round trips are accepted,
# impossible terminator counts are rejected with "bad data".

count=1
printcount() {
    echo "$1 $count $2"
    count=$(expr "$count" + 1)
}

test_root=${C_TAP_BUILD:-}
if [ -z "$test_root" ]; then
    test_root=$(dirname "$0")
    test_root=$(cd "$test_root/.." && pwd) || exit 1
fi
encode="$test_root/../frontends/encode"
decode="$test_root/../frontends/decode"
if [ ! -x "$encode" ] || [ ! -x "$decode" ]; then
    echo 'Could not find encode and decode' >&2
    exit 1
fi

tmp=$(mktemp -d "${TMPDIR:-/tmp}/inn-decode-bounds.XXXXXXXX") || exit 1
trap 'rm -rf "$tmp"' 0

# Print stderr of a failed decode as TAP diagnostics.
showerr() {
    sed 's/^/# /' "$tmp/stderr" | head -40
}

# Expect decode to die with "bad data" and exit status 1.  Blocks before the
# bad terminator may already be written, so the output must be a prefix of
# the original input ($tmp/input) and nothing more.
rejected() {
    "$decode" <"$1" >"$tmp/output" 2>"$tmp/stderr"
    status=$?
    len=$(wc -c <"$tmp/output" | tr -d ' ')
    dd if="$tmp/input" of="$tmp/prefix" bs=1 count="$len" 2>/dev/null
    if [ "$status" -eq 1 ] && cmp -s "$tmp/prefix" "$tmp/output" \
        && grep 'bad data' "$tmp/stderr" >/dev/null 2>&1 \
        && ! grep 'AddressSanitizer' "$tmp/stderr" >/dev/null 2>&1; then
        printcount "ok" "- $2"
    else
        echo "# exit status $status, output bytes $(wc -c <"$tmp/output")"
        showerr
        printcount "not ok" "- $2"
    fi
}

echo 5

# Round trips over input lengths 0 to 64, binary and text bytes.
printf '\000\001\177\200\377abcdefghijklmnopqrstuvwxyz0123456789' >"$tmp/src"
printf 'ABCDEFGHIJKLMNOPQRSTUVWXYZ\012\015\011 ~!' >>"$tmp/src"
bad=
n=0
while [ "$n" -le 64 ]; do
    dd if="$tmp/src" of="$tmp/input" bs=1 count="$n" 2>/dev/null
    "$encode" <"$tmp/input" >"$tmp/encoded"
    if ! "$decode" <"$tmp/encoded" >"$tmp/decoded" 2>"$tmp/stderr" \
        || [ -s "$tmp/stderr" ] || ! cmp -s "$tmp/input" "$tmp/decoded"; then
        bad="$bad $n"
    fi
    n=$(expr "$n" + 1)
done
if [ -z "$bad" ]; then
    printcount "ok" "- round trips for lengths 0 to 64"
else
    echo "# failed lengths:$bad"
    printcount "not ok" "- round trips for lengths 0 to 64"
fi

# Thirty-six input bytes end with the valid terminal count 13 ("zz-").
# Raise it to 14 ("zz."), one more than the encoder can produce.  The
# encoded data has no newline; tr removes one a sed may add.
printf '0123456789abcdefghijklmnopqrstuvwxyz' >"$tmp/input"
"$encode" <"$tmp/input" >"$tmp/encoded"
sed 's/zz-/zz./' "$tmp/encoded" | tr -d '\012' >"$tmp/count14"
if cmp -s "$tmp/encoded" "$tmp/count14"; then
    echo 'Bail out! could not build the count 14 stream'
    exit 1
fi
rejected "$tmp/count14" "terminal count 14 is rejected"

# One input byte ends with count 4 ("zz$") and a final block of four
# characters.  Count 13 ("zz-") is possible in general but not for this
# final block.
printf 'A' >"$tmp/input"
"$encode" <"$tmp/input" >"$tmp/encoded"
sed 's/^zz\$/zz-/' "$tmp/encoded" | tr -d '\012' >"$tmp/count13"
if cmp -s "$tmp/encoded" "$tmp/count13"; then
    echo 'Bail out! could not build the inconsistent count stream'
    exit 1
fi
rejected "$tmp/count13" "count larger than the final block is rejected"

# A terminator without a following block cannot supply any decoded bytes.
: >"$tmp/input"
printf 'zz!' >"$tmp/no-block"
rejected "$tmp/no-block" "count without a final block is rejected"

# A single encoded character needs padding before it can be unpacked.
printf '!' >"$tmp/odd"
status=0
"$decode" <"$tmp/odd" >"$tmp/output" 2>"$tmp/stderr" || status=$?
if [ "$status" -eq 0 ] && [ ! -s "$tmp/output" ] \
    && grep 'badly-terminated file' "$tmp/stderr" >/dev/null 2>&1; then
    printcount "ok" "- odd-length input is padded"
else
    echo "# exit status $status, output bytes $(wc -c <"$tmp/output")"
    showerr
    printcount "not ok" "- odd-length input is padded"
fi
