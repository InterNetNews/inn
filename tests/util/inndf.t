#! /bin/sh
#
# Test suite for inndf.

UNAME_SYSTEM=$( (uname -s) 2>/dev/null)

# The count starts at 1 and is updated each time ok is printed.  printcount
# takes "ok" or "not ok".
count=1
printcount() {
    echo "$1 $count $2"
    count=$(expr $count + 1)
}

# Find the right directory.
inndf="../../backends/inndf"
makehistory="../../expire/makehistory"
dirs='../data data tests/data'
for dir in $dirs; do
    if [ -r "$dir/articles/1" ]; then
        cd "$dir" || exit 1
        break
    fi
done
if [ ! -x "$inndf" ]; then
    echo "Could not find inndf" >&2
    exit 1
fi

# Print out the count of tests.
echo 6

# Make sure df -k works, or we have to just skip this test.
if df -k . >/dev/null 2>&1; then
    if [ -z "${UNAME_SYSTEM##IRIX[[:alnum:]]*}" ]; then
        real=$(df -k . | sed 1d | tr -d '\r\n' | awk '{ print $5 }')
    else
        real=$(df -k . | sed 1d | tr -d '\r\n' | awk '{ print $4 }')
    fi
    try=$($inndf .)
    diff=$(expr "$real" - "$try")
    if [ "$diff" -gt 30000 ] || [ "$diff" -lt -30000 ]; then
        printcount "not ok"
    else
        printcount "ok"
    fi
else
    printcount "ok" "# skip"
fi

# Find the free-inode column by its heading.  BusyBox calls it Available
# in its inode table.  A long filesystem name may wrap onto its own line.
free_inodes() {
    printf '%s\n' "$1" | LC_ALL=C awk -v option="$2" '
        NR == 1 {
            # System V df labels its first column "Mount Dir".
            if ($1 == "Mount" && $2 == "Dir" && $5 == "avail")
                col = 4
            for (i = 1; i <= NF; i++)
                if (tolower($i) ~ /^(ifree|iavail)$/ ||
                    ($2 == "Inodes" && $i == "Available"))
                    col = i
            next
        }
        { sub(/\r$/, ""); row = row " " $0 }
        END {
            $0 = row
            if (option == "-F" && NF >= 3) print $NF
            else if (col) print $col
        }'
}

# Sample df on both sides of inndf because other processes can change the
# count between measurements.  Return failure if the first df call fails
# so the caller can try another df.
check_free_inodes() {
    df_before=$(LC_ALL=C "$@" . 2>/dev/null) || return 1
    before=$(free_inodes "$df_before" "$2")
    try=$("$inndf" -i .)
    status=$?
    df_after=$(LC_ALL=C "$@" .)
    df_status=$?
    after=$(free_inodes "$df_after" "$2")
    if [ "$status" -eq 0 ] && [ "$df_status" -eq 0 ] \
        && LC_ALL=C awk -v n="$try" -v a="$before" -v b="$after" '
        # inndf caps large counts and reports the cap for filesystems
        # without inodes.  df may report those as "-", "-1", or zero.
        function sample(v) {
            if (v == "-" || v == "-1") return n == cap ? cap : -1
            if (v !~ /^[0-9]+$/) return -1
            v += 0
            if (v > cap || (v == 0 && n == cap)) return cap
            return v
        }
        BEGIN {
            cap = 2147483647
            if (n !~ /^[0-9]+$/ || n + 0 > cap) exit 1
            n += 0
            a = sample(a)
            b = sample(b)
            if (a < 0 || b < 0) exit 1
            if (n == cap) exit !(a == cap || b == cap)
            lo = a < b ? a : b
            hi = a > b ? a : b
            exit !(n >= lo - 5000 && n <= hi + 5000)
        }
    '; then
        printcount "ok"
    else
        printcount "not ok" "# df before=$before, inndf=$try (exit $status), df after=$after (exit $df_status)"
    fi
    return 0
}

# Native AIX df needs %n to include free inodes as its last field.
# The XPG4 df on illumos lacks -i, but GNU df may also be installed.
case $UNAME_SYSTEM in
AIX) check_free_inodes df -F '%n' || check_free_inodes df -i ;;
SunOS) check_free_inodes df -i || check_free_inodes /usr/gnu/bin/df -i ;;
*) check_free_inodes df -i ;;
esac || printcount "ok" "# skip df cannot report free inodes"

# Create a message spool so that we can use makehistory to generate an
# overview database.  Clean up even if either rebuild fails.
trap 'rm -rf spool ov-tmp tmp run db/group.index' 0
mkdir -p spool/example/config
mkdir -p spool/example/test
cp articles/1 spool/example/test/1
cp articles/2 spool/example/config/1
cp articles/3 spool/example/test/2
cp articles/4 spool/example/test/3
rm -f spool/example/config/2
ln -s ../test/2 spool/example/config/2

# First, generate a tradindexed overview to test inndf -n and make sure that
# inndf -o returns the appropriate thing.
INN_TESTSUITE=1
export INN_TESTSUITE
INNCONF="etc/inn-tdx.conf"
export INNCONF
mkdir -p ov-tmp tmp run
touch spool/tradspool.map
# Four articles fill two batches.  The final flush at the end of the
# spool must leave the already closed temporary file alone.
if ! "${PERL:-perl}" -e 'alarm 15; exec @ARGV or die "exec $ARGV[0]: $!\n"' \
    "$makehistory" -x -O -l 2; then
    echo "makehistory failed, unable to continue" >&2
    exit 1
fi
out=$($inndf -n)
if [ "$out" = "5 overview records stored" ]; then
    printcount "ok"
else
    printcount "not ok"
fi
out=$($inndf -o)
if [ "$out" = "Space used is meaningless for the tradindexed method" ]; then
    printcount "ok"
else
    printcount "not ok"
fi

# Delete that overview and then create a buffindexed overview, testing both
# inndf -n and inndf -o.
rm -rf ov-tmp
mkdir ov-tmp
dd if=/dev/zero of=ov-tmp/buffer bs=1024k count=1 >/dev/null 2>&1
INNCONF="etc/inn-bfx.conf"
export INNCONF
if ! $makehistory -x -O >/dev/null 2>&1; then
    echo "makehistory failed, unable to continue" >&2
    exit 1
fi
out=$($inndf -n)
if [ "$out" = "5 overview records stored" ]; then
    printcount "ok"
else
    echo "$out"
    printcount "not ok"
fi
out=$($inndf -o | sed 's/\...%/\.00%/')
if [ "$out" = "3.00% overview space used" ]; then
    printcount "ok"
else
    echo "$out"
    printcount "not ok"
fi
