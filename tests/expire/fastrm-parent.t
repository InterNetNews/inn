#! /bin/sh
# In a sorted list, the files of a directory can come before and after those of
# a subdirectory: alt/2, alt/3d/1, alt/4.
# Also test returning from a sibling directory with unsorted input.

. "${C_TAP_SOURCE:-.}/tap/libtap.sh"
fastrm=${FASTRM:-${C_TAP_BUILD:-.}/../expire/fastrm}
fastrm=$(cd "$(dirname "$fastrm")" && pwd)/fastrm
test -x "$fastrm" || bail "cannot find fastrm"

tmpdir=${TMPDIR:-/tmp}
work=$(mktemp -d "${tmpdir%/}/fastrm-parent.XXXXXXXX") || bail "mktemp failed"
trap 'rm -rf "$work"' 0

plan 24
trap 'rm -rf "$work"; finish' 0

for layout in parent sibling; do
    case $layout in
    parent) other=alt/3d ;;
    sibling) other=misc ;;
    esac
    spool="$work/$layout"
    for options in "" "-s1" "-u" "-u -s1"; do
        mkdir -p "$spool/alt" "$spool/$other" || bail "mkdir failed"
        for file in alt/1 alt/2 alt/20 "$other/1" "$other/4" "$other/5" \
            alt/4 alt/5; do
            : >"$spool/$file"
        done
        # Force sorting with -s1, since each batch has fewer than five files.
        # The sibling transition exercises relative traversal with -u.
        # The options are separate words.
        # shellcheck disable=SC2086
        printf '%s\n' alt/1 alt/2 alt/20 "$other/1" alt/4 alt/5 \
            | "$fastrm" $options "$spool" 2>&1
        status=$?
        ok "$layout with options '$options' succeeds" test "$status" -eq 0
        (cd "$spool" && find . -type f | sort) >"$work/left"
        printf './%s\n' "$other/4" "$other/5" >"$work/right"
        ok "$layout with options '$options' removes only listed files" \
            cmp "$work/left" "$work/right"
        ok "$layout with options '$options' keeps unlisted files" \
            test -e "$spool/$other/4"
    done
done
