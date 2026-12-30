#! /bin/sh
# In a sorted list, the files of a directory can come before and after those of
# a subdirectory: alt/2, alt/3d/1, alt/4.

. "${C_TAP_SOURCE:-.}/tap/libtap.sh"
fastrm=${FASTRM:-${C_TAP_BUILD:-.}/../expire/fastrm}
fastrm=$(cd "$(dirname "$fastrm")" && pwd)/fastrm
test -x "$fastrm" || bail "cannot find fastrm"

tmpdir=${TMPDIR:-/tmp}
work=$(mktemp -d "${tmpdir%/}/fastrm-parent.XXXXXXXX") || bail "mktemp failed"
trap 'rm -rf "$work"' 0

plan 12
trap 'rm -rf "$work"; finish' 0

for options in "" "-s1" "-u" "-u -s1"; do
    mkdir -p "$work/alt/3d" || bail "mkdir failed"
    for file in 1 2 20 3d/1 3d/4 3d/5 4 5; do
        : >"$work/alt/$file"
    done
    # The options are separate words.
    # shellcheck disable=SC2086
    printf 'alt/%s\n' 1 2 20 3d/1 4 5 | "$fastrm" $options "$work" 2>&1
    status=$?
    ok "options '$options': fastrm succeeds" test "$status" -eq 0
    (cd "$work" && find alt -type f | sort) >"$work/left"
    printf 'alt/3d/%s\n' 4 5 >"$work/right"
    ok "options '$options': only the listed files are removed" \
        cmp "$work/left" "$work/right"
    ok "options '$options': files of the subdirectory are kept" \
        test -e "$work/alt/3d/4"
done
