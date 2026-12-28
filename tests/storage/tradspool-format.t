#! /bin/sh
# Test retrieval of wire and native articles from the same tradspool.

. "${C_TAP_SOURCE:-.}/tap/libtap.sh"
plan 23

root=$(cd "${C_TAP_BUILD:-.}/.." && pwd) || bail "cannot find build tree"
data=$(cd "${C_TAP_SOURCE:-.}/data" && pwd) || bail "cannot find test data"
work=$(mktemp -d "${TMPDIR:-/tmp}/tradspool-format.XXXXXXXX") \
    || bail "mktemp failed"
work=$(cd "$work" && pwd) || bail "cannot find temporary directory"
trap 'rm -rf "$work"; finish' 0
cd "$work" || bail "cannot enter temporary directory"
mkdir etc spool db || bail "cannot create test directories"
cp "$data/etc/storage.conf" etc/ || bail "cannot copy storage.conf"
cp "$data/db/active" db/ || bail "cannot copy active"
INNCONF="$work/etc/inn.conf"
export INNCONF
sm="$root/frontends/sm"

configure() {
    sed '/^wireformat:/d; /^articlemmap:/d' "$data/etc/inn.conf" >"$INNCONF" \
        || bail "cannot copy inn.conf"
    printf 'wireformat: %s\narticlemmap: %s\n' "$1" "$2" >>"$INNCONF" \
        || bail "cannot configure tradspool"
}

# End the body with a dot on a line by itself to check dot-stuffing.
headers() {
    printf 'X-Note: one\ntwo\r\n'
    printf '%s\r\n' 'Newsgroups: example.test' \
        "Xref: news.example.com example.test:$1"
}

article() {
    cat "$1"
    printf '\r\n..\r\n.\r\n'
}

# A bare LF in the first field must survive storage in wire format.
configure true true
headers 1 >wire.head
article wire.head >wire
wire_token=$("$sm" -s -R <wire) || bail "cannot store wire article"
ok "wireformat stores the original bytes" cmp -s wire spool/example/test/1

# Storing in native format normalizes the bare LF on retrieval.
configure false true
headers 2 >input.head
article input.head >input
native_token=$("$sm" -s -R <input) || bail "cannot store native article"
printf '%s\n' 'X-Note: one' 'two' 'Newsgroups: example.test' \
    'Xref: news.example.com example.test:2' '' '.' >native
ok "native storage strips NNTP framing" cmp -s native spool/example/test/2
printf '%s\r\n' 'X-Note: one' 'two' 'Newsgroups: example.test' \
    'Xref: news.example.com example.test:2' >normalized.head
article normalized.head >normalized

# The native copy would end with what looks like an NNTP terminator.
# Keeping the wire article also preserves the bare LF in its first field.
headers 3 >ambiguous
printf '\r\nend\r\r\n..\r\r\n.\r\n' >>ambiguous
kept_token=$("$sm" -s -R <ambiguous) || bail "cannot store ambiguous article"
ok "keep wire bytes when the native copy would be ambiguous" \
    cmp -s ambiguous spool/example/test/3

check_retrieval() {
    expected=$1
    shift
    "$sm" -R "$@" >out && cmp -s "$expected" out
}

for format in true false; do
    for mmap in true false; do
        configure "$format" "$mmap"
        settings="wireformat=$format articlemmap=$mmap"
        ok "preserve wire article with $settings" \
            check_retrieval wire "$wire_token"
        ok "preserve wire headers with $settings" \
            check_retrieval wire.head -H "$wire_token"
        ok "convert native article with $settings" \
            check_retrieval normalized "$native_token"
        ok "convert native headers with $settings" \
            check_retrieval normalized.head -H "$native_token"
        ok "read back the retained wire bytes with $settings" \
            check_retrieval ambiguous "$kept_token"
    done
done
