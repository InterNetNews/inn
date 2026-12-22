#! /bin/sh
#
# tradspool stores a crossposted article once and links it under the other
# groups of its Xref header field.  When one of these links cannot be made,
# the store fails; the article file and the links already made must then be
# removed, so that the spool keeps no copy of an article that has no token
# and the same article can be stored again later.

count=1
printcount() {
    echo "$1 $count $2"
    count=$(expr $count + 1)
}

# Find the right directory.
dirs='../data data tests/data'
for dir in $dirs; do
    if [ -r "$dir/articles/1" ]; then
        cd "$dir" || exit 1
        break
    fi
done
data=$(pwd)
sm="$data/../../frontends/sm"
fastrm="$data/../../expire/fastrm"
if [ ! -x "$sm" ]; then
    echo "Could not find sm" >&2
    exit 1
fi
if [ ! -x "$fastrm" ]; then
    echo "Could not find fastrm" >&2
    exit 1
fi

echo 1..15

# A private spool, so that sm.t and repeated runs do not interfere.
tmp="$data/tradspool-xpost.tmp"
rm -rf "$tmp"
mkdir -p "$tmp/etc" "$tmp/spool" "$tmp/db"
cp etc/inn.conf etc/storage.conf "$tmp/etc/"
cp db/active "$tmp/db/"
cd "$tmp" || exit 1
INNCONF=etc/inn.conf
export INNCONF

# Article 1, crossposted to three groups.
sed -e 's/^Xref: news\.example\.com example\.test:1$/Xref: news.example.com example.test:1 example.config:1 example.weird:1/' \
    -e 's/<example-1@/<example-xpost@/' "$data/articles/1" >xpost
if ! grep -q '^Xref: .* example.weird:1$' xpost; then
    echo "Bail out! cannot build the crossposted article"
    exit 1
fi

# A file already at the third group's path: link() and symlink() both fail
# there, so the store fails after the article file and the link in
# example.config were made.
mkdir -p spool/example/weird
echo blocker >spool/example/weird/1

if "$sm" -s <xpost >out 2>err; then
    printcount "not ok" "# store with a blocked link succeeded: $(cat out)"
else
    printcount "ok" "# store with a blocked link fails"
fi
sed 's/^/# sm: /' err
if [ ! -e spool/example/test/1 ]; then
    printcount "ok" "# article file removed after the failed store"
else
    printcount "not ok" "# article file spool/example/test/1 left behind"
fi
if [ ! -e spool/example/config/1 ]; then
    printcount "ok" "# link in example.config removed after the failed store"
else
    printcount "not ok" "# link spool/example/config/1 left behind"
fi
if [ "$(cat spool/example/weird/1 2>/dev/null)" = blocker ]; then
    printcount "ok" "# the file in the way is left alone"
else
    printcount "not ok" "# the file in the way was changed or removed"
fi

# Once the path is free, the same article can be stored.
rm -f spool/example/weird/1
if "$sm" -s <xpost >out 2>err; then
    printcount "ok" "# store again after the blocker is gone"
else
    printcount "not ok" "# store again after the blocker is gone fails"
    sed 's/^/# sm: /' err
fi
if [ -r spool/example/test/1 ] && [ -r spool/example/config/1 ] \
    && [ -r spool/example/weird/1 ]; then
    printcount "ok" "# article stored under all three groups"
else
    printcount "not ok" "# article not stored under all three groups"
fi

# A directory in place of a link makes unlink fail even when running
# as root.  First cancel a missing article so a stale SMERR_NOENT would
# make fastrm silently ignore the failure.
token=$(cat out)
rm -f spool/example/config/1
mkdir spool/example/config/1 || exit 1
printf '%s\n' '@000000000000000000000000000000000000@' "$token" >list
if "$fastrm" -e "$tmp" <list >out 2>err; then
    printcount "not ok" "# fastrm ignored an unlink failure"
else
    printcount "ok" "# fastrm reports the failed unlink"
fi
if grep -q "can't cancel $token: " err; then
    printcount "ok" "# fastrm identifies the failed cancellation"
else
    printcount "not ok" "# missing cancellation diagnostic"
    sed 's/^/# fastrm: /' err
fi

if [ -f spool/example/test/1 ]; then
    printcount "ok" "# failed cancellation preserves a valid primary"
else
    printcount "not ok" "# failed cancellation removed the primary"
fi

# Retry with both secondary links absent.  The first was replaced by the
# directory, and the first attempt already removed the second.
rmdir spool/example/config/1 || exit 1
if "$fastrm" -e "$tmp" <list >out 2>err; then
    printcount "ok" "# retry accepts already removed crosspost links"
else
    printcount "not ok" "# retry failed after repairing the spool"
    sed 's/^/# fastrm: /' err
fi
if [ ! -e spool/example/test/1 ]; then
    printcount "ok" "# successful retry removes the primary"
else
    printcount "not ok" "# successful retry left the primary behind"
fi

# Cancel the missing primary article first.  The next cancellation
# must report its own error even if open left ENOENT in errno.
check_cancel_error() {
    printf '%s\n' "$token" "$1" >list
    if "$fastrm" -e "$tmp" <list >out 2>err; then
        printcount "not ok" "# fastrm ignored $3"
    elif grep -Fq "can't cancel $1: $2" err; then
        printcount "ok" "# fastrm reports $3"
    else
        printcount "not ok" "# wrong diagnostic for $3"
        sed 's/^/# fastrm: /' err
    fi
}

# Newsgroup numbers start at one.
unmapped=@050000000000000000000000000000000000@
check_cancel_error "$unmapped" "newsgroup number not in tradspool.map" \
    "an unmapped newsgroup"

# Store another article to get a valid token, then truncate the first
# header line.  Both ways of reading the article check for a newline.
sed 's/example\.test:1$/example.test:2/' "$data/articles/1" >second
corrupt=$("$sm" -s <second) || exit 1
for mmap in true false; do
    cp "$data/etc/inn.conf" etc/inn.conf || exit 1
    echo "articlemmap: $mmap" >>etc/inn.conf || exit 1
    printf 'Path: truncated' >spool/example/test/2 || exit 1
    check_cancel_error "$corrupt" "corrupt article" \
        "a corrupt article with articlemmap=$mmap"
done

# A NUL at the start of the Xref body leaves no entries to parse.
printf 'Path: news\r\nXref: \000\r\n\r\nbody\r\n.\r\n' >spool/example/test/2 || exit 1
check_cancel_error "$corrupt" "bogus Xref header field body" "a corrupt Xref"

cd "$data" || exit 1
rm -rf "$tmp"
