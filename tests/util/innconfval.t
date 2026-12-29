#! /bin/sh
# Test innconfval queries, output formats, and configuration checks.

. "${C_TAP_SOURCE:-.}/tap/libtap.sh"
plan 22

root=${C_TAP_BUILD:-.}/..
innconfval="$root/frontends/innconfval"
test -x "$innconfval" || bail "cannot find innconfval"
version=$(sed -n 's/^#define INN_VERSION_STRING "\(.*\)"$/\1/p' \
    "$root/include/inn/version.h")
test -n "$version" || bail "cannot determine INN version"
work=$(mktemp -d "${TMPDIR:-/tmp}/innconfval.XXXXXXXX") || bail "mktemp failed"
trap 'rm -rf "$work"; finish' 0

unset ORGANIZATION FROMHOST NNTPSERVER INND_BIND_ADDRESS INND_BIND_ADDRESS6
INNCONF="$work/inn.conf"
export INNCONF
cat >"$INNCONF" <<'EOF' || bail "cannot write inn.conf"
domain: news.example.com
mta: "/usr/sbin/sendmail -oi -oem %s"
hismethod: hisv6
enableoverview: false
extraoverviewhidden: [ Path Organization ]
pathnews: .
organization: "Editor's News"
maxforks: 17
EOF
cat >"$work/inn-secrets.conf" <<'EOF' || bail "cannot write inn-secrets.conf"
cancels {
    canlockuser: [ first second ]
}
EOF

run_innconfval() {
    "${PERL:-perl}" -e 'alarm 15; exec @ARGV or die "exec $ARGV[0]: $!\n"' \
        "$innconfval" "$@"
}

# ok_program combines both streams.  Check only standard output for each
# query and collect any diagnostics for a separate check.
query() {
    run_innconfval "$@" 2>>"$work/query.err"
}

ok_program "single value" 0 "Editor's News" query organization
ok_program "values in argument order" 0 '17
false
news.example.com' query maxforks enableoverview domain
ok_program "unknown parameter" 1 '' query nonexistent
ok_program "Perl string" 0 "\$organization = 'Editor\\'s News';" \
    query -p organization
ok_program "shell string" 0 \
    "ORGANIZATION='Editor'\\''s News'; export ORGANIZATION;" \
    query -s organization
ok_program "Tcl list" 0 \
    'set inn_extraoverviewhidden { "Path" "Organization" }' \
    query -t extraoverviewhidden
ok_program "Perl list" 0 "@extraoverviewhidden = ( 'Path', 'Organization' );" \
    query -p extraoverviewhidden
ok_program "list from inn-secrets.conf" 0 '[ first second ]' \
    query -F inn-secrets.conf -f "$work/inn-secrets.conf" canlockuser

ok_program "version option" 0 "$version" query -v
ok_program "version parameter" 0 "$version" query version
ok_program "Perl version" 0 "\$version = '$version';" query -pv
ok_program "shell version" 0 "VERSION='$version'; export VERSION" query -sv
ok_program "Tcl version" 0 "set inn_version \"$version\"" query -tv
ok "queries leave standard error empty" test ! -s "$work/query.err"

# Check selected lines since the full dump depends on the build settings.
dump() {
    run_innconfval -s >"$work/dump" 2>"$work/dump.err"
}
ok "dump all parameters" dump
ok "dump leaves standard error empty" test ! -s "$work/dump.err"
ok "dump includes configured value" grep -Fxq \
    'MAXFORKS=17; export MAXFORKS;' "$work/dump"
ok "dump includes version" grep -Fxq "VERSION='$version'; export VERSION" \
    "$work/dump"

cp "$INNCONF" "$work/bad.conf" || bail "cannot copy inn.conf"
echo 'nonexistent: true' >>"$work/bad.conf" || bail "cannot add parameter"
run_innconfval -C -F inn.conf -f "$work/bad.conf" >"$work/out" 2>"$work/err"
status=$?
ok "reject unknown setting" test "$status" -eq 1
ok "no values on standard output during check" test ! -s "$work/out"
ok "report unknown setting on standard error" grep -Fq \
    'unknown parameter nonexistent' "$work/err"

INNCONF="$work/missing"
ok_program "-i overrides INNCONF" 0 '' run_innconfval -C -i "$work/inn.conf"
