#! /bin/sh
#
# tradspool keeps the article number in a 32-bit token field.  Storing an
# article whose primary Xref number does not fit must fail instead of
# returning the token of another article.  Crosspost links must use the
# same validation and file names during storage and removal.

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
printfiles="$data/../../tests/storage/tradspool.t"
if [ ! -x "$sm" ]; then
    echo "Could not find sm" >&2
    exit 1
fi

echo 20

# A private spool, so that sm.t and repeated runs do not interfere.
tmp="$data/tradspool-artnum.tmp"
rm -rf "$tmp"
mkdir -p "$tmp/etc" "$tmp/spool" "$tmp/db"
cp etc/inn.conf etc/storage.conf "$tmp/etc/"
cp db/active "$tmp/db/"
cd "$tmp" || exit 1
INNCONF=etc/inn.conf
export INNCONF

# Article 1 in example.test.
token1=$("$sm" -s <"$data/articles/1")
if [ $? = 0 ] && [ -r spool/example/test/1 ]; then
    printcount "ok" "# store example.test:1"
else
    printcount "not ok" "# store example.test:1"
fi

# The same group, article number 2^32 + 1.
sed -e 's/example\.test:1/example.test:4294967297/' \
    -e 's/<example-1@/<example-big@/' "$data/articles/1" >big
token2=$("$sm" -s <big 2>/dev/null)
if [ $? != 0 ]; then
    printcount "ok" "# store example.test:4294967297 refused"
else
    printcount "not ok" "# store example.test:4294967297 accepted: $token2 (example.test:1 is $token1)"
fi
if [ ! -e spool/example/test/4294967297 ]; then
    printcount "ok" "# no spool file for 4294967297"
else
    printcount "not ok" "# spool file for 4294967297 written"
fi

# Leading zeros in either the primary or a crossposted article number must
# produce the same names for delayed removal as they do during storage.
sed -e 's/^Xref: .*/Xref: news.example.com example.config:007 example.test:008/' \
    -e 's/<example-1@/<example-padded@/' "$data/articles/1" >padded
if "$sm" -s <padded >padded.token && [ -r spool/example/config/7 ] \
    && [ -r spool/example/test/8 ]; then
    printcount "ok" "# zero-padded numbers stored as decimal file names"
else
    printcount "not ok" "# zero-padded article was not stored"
fi
if "$printfiles" --printfiles example.config:007 example.test:008 >list \
    && "$fastrm" -e "$tmp/spool" <list; then
    printcount "ok" "# delayed removal succeeds"
else
    printcount "not ok" "# delayed removal failed"
fi
if [ ! -e spool/example/config/7 ] && [ ! -e spool/example/test/8 ]; then
    printcount "ok" "# delayed removal deletes both stored files"
else
    printcount "not ok" "# delayed removal left a stored file behind"
fi

# Invalid crosspost numbers must not create links that delayed removal
# skips.  Keep a valid entry after the invalid one to check that storage
# and removal continue, including the largest supported article number.
for pair in '4294967297 4294967297' '12x 12'; do
    set -- $pair
    number=$1
    legacy_number=$2
    entries="example.test:3 example.config:$number example.valid:04294967295"
    sed -e "s/^Xref: .*/Xref: news.example.com $entries/" \
        -e 's/<example-1@/<example-crosspost@/' "$data/articles/1" >crosspost
    if "$sm" -s <crosspost >crosspost.token \
        && [ -r spool/example/test/3 ] \
        && [ -r spool/example/valid/4294967295 ]; then
        printcount "ok" "# store valid crossposts around $number"
    else
        printcount "not ok" "# store valid crossposts around $number"
    fi
    if [ -z "$(find spool/example/config ! -type d -print)" ]; then
        printcount "ok" "# no link stored for $number"
    else
        printcount "not ok" "# link stored for $number"
    fi
    if "$printfiles" --printfiles $entries >list 2>errors \
        && "$fastrm" -e "$tmp/spool" <list \
        && [ ! -e spool/example/test/3 ] \
        && [ ! -e spool/example/valid/4294967295 ] \
        && [ -z "$(find spool/example/config ! -type d -print)" ]; then
        printcount "ok" "# delayed removal leaves no crossposts for $number"
    else
        printcount "not ok" "# delayed removal leaves a crosspost for $number"
    fi
    rm -f spool/example/config/*

    # Cancellation must skip the same entries as storage.  Put an
    # unrelated file at the path that atol used to derive from the bad
    # number, and require cancellation to leave it alone.
    if "$sm" -s <crosspost >crosspost.token \
        && [ -r spool/example/test/3 ] \
        && [ -r spool/example/valid/4294967295 ]; then
        printcount "ok" "# store crosspost for immediate cancellation"
    else
        printcount "not ok" "# store crosspost for immediate cancellation"
    fi
    rm -f spool/example/config/*
    mkdir -p spool/example/config
    echo unrelated >unrelated
    cp unrelated "spool/example/config/$legacy_number"
    if "$sm" -r <crosspost.token; then
        printcount "ok" "# cancellation with $number succeeds"
    else
        printcount "not ok" "# cancellation with $number fails"
    fi
    if [ ! -e spool/example/test/3 ] \
        && [ ! -e spool/example/valid/4294967295 ]; then
        printcount "ok" "# cancellation removes valid crossposts"
    else
        printcount "not ok" "# cancellation leaves valid crossposts"
    fi
    if cmp unrelated "spool/example/config/$legacy_number" >/dev/null 2>&1; then
        printcount "ok" "# cancellation skips the path derived from $number"
    else
        printcount "not ok" "# cancellation removes the path derived from $number"
    fi
    rm -f "spool/example/config/$legacy_number"
done

cd "$data" || exit 1
rm -rf "$tmp"
