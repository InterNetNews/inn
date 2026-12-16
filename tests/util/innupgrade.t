#! /bin/sh
#
# Test suite for innupgrade.

# The count starts at 1 and is updated each time ok is printed.  printcount
# takes "ok" or "not ok".
count=1
printcount() {
    echo "$1 $count $2"
    count=$(expr $count + 1)
}

# Run innupgrade with the given arguments and expect it to succeed.
run() {
    "${PERL:-perl}" -Tw ${innupgrade} "$@"
    if [ $? = 0 ]; then
        printcount "ok"
    else
        printcount "not ok"
    fi
}

# Make sure that a file does not exist.
notexists() {
    if [ -e "$1" ] || [ -L "$1" ]; then
        printcount "not ok"
    else
        printcount "ok"
    fi
}

# Given two files, make sure that the first file exists and that its contents
# match the contents of the second file.
compare() {
    if [ -r "$1" ] && diff "$1" "$2"; then
        printcount "ok"
    else
        printcount "not ok"
    fi
}

# Find the right directory.
innupgrade="../../scripts/innupgrade"
dirs='../data data tests/data'
for dir in $dirs; do
    if [ -r "$dir/upgrade/inn.conf" ]; then
        cd "$dir" || exit 1
        break
    fi
done
if [ ! -x "$innupgrade" ]; then
    echo "Could not find innupgrade" >&2
    exit 1
fi

# Print out the number of tests
echo 29

# Save backup copies.
cp "upgrade/incoming.conf" "upgrade/incoming.conf.bad"
cp "upgrade/inn.conf" "upgrade/inn.conf.bad"
cp "upgrade/newsfeeds" "upgrade/newsfeeds.bad"
cp "upgrade/readers.conf" "upgrade/readers.conf.bad"

# Check the exit status and the first physical line of each diagnostic.
# Use a separate file since copied fixtures can be read-only.
check_feeds() {
    cat >"upgrade/feeds" || exit 1
    cp "upgrade/feeds" "upgrade/obsolete" || exit 1
    if "${PERL:-perl}" -Tw "$innupgrade" -t newsfeeds -f upgrade/feeds \
        2>upgrade/errors; then
        result=warn
        message="check for imapfeed"
    else
        result=stop
        message="imapfeed was removed"
    fi
    if [ "$result" = "$1" ]; then
        printcount "ok"
    else
        printcount "not ok"
    fi
    shift
    lines=$(sed -n "/$message/s/^feeds:\([0-9][0-9]*\): .*/\1/p" upgrade/errors)
    if [ "$lines" = "$(printf '%s\n' "$@")" ]; then
        printcount "ok"
    else
        cat upgrade/errors >&2
        printcount "not ok"
    fi
    compare "upgrade/feeds" "upgrade/obsolete"
    notexists "upgrade/feeds.OLD"
    rm -f "upgrade/feeds" "upgrade/obsolete" "upgrade/errors" "upgrade/feeds.OLD"
}

# Refuse the whole file before rewriting even an unrelated startinnfeed.
check_feeds stop 3 6 9 10 11 <<'END'
normal!:!*:Tc,Wnm*:/usr/local/news/bin/startinnfeed
before:local.*:Tm:mail!
mail!:!*:Tc,Wnm*:/usr/local/news/bin/imapfeed -y
after:local.*:Tm:mail!
#disabled!:!*:Tc,Wnm*:/usr/local/news/bin/imapfeed
wrapped!:!*:Tc,Wnm*:/usr/local/news/bin/startinnfeed \

    imapfeed -y
quoted!:!*:Tx:"/usr/local/news/bin/imapfeed" -y
shell!:!*:Tp:/usr/local/news/bin/imapfeed;
last!:!*:Tf,Tc:/usr/local/news/bin/imapfeed
END

# Warn about possible indirect uses without trying to interpret them.
check_feeds warn 2 3 5 6 <<'END'
$CHANNEL=Wnm*, Tc
mail!:!*:$CHANNEL:/usr/local/news/bin/imapfeed
$PROGRAM=/usr/local/news/bin/imapfeed
direct!:!*:Tc:$PROGRAM
wrapper!:!*:Tc:/usr/local/bin/wrapper imapfeed
legacy!:!*:$CHANNEL:/usr/local/news/bin/startinnfeed imapfeed
archive:local.*:Tc,Tf:imapfeed
config!:!*:Tc:/usr/local/news/bin/innfeed -c imapfeed
END

# Directory upgrades must leave unrelated files with these names alone.
cp "upgrade/newsfeeds.bad" "upgrade/imapfeed"
ln -s newsfeeds "upgrade/imapfeed.8" || exit 1

# Upgrade everything in the directory.
run "upgrade"
compare "upgrade/imapfeed" "upgrade/newsfeeds.bad"
notexists "upgrade/imapfeed.OLD"
if [ -L "upgrade/imapfeed.8" ]; then
    printcount "ok"
else
    printcount "not ok"
fi
compare "upgrade/incoming.conf.OLD" "upgrade/incoming.conf.bad"
compare "upgrade/inn.conf.OLD" "upgrade/inn.conf.bad"
compare "upgrade/newsfeeds.OLD" "upgrade/newsfeeds.bad"
compare "upgrade/readers.conf.OLD" "upgrade/readers.conf.bad"
compare "upgrade/incoming.conf" "upgrade/incoming.conf.ok"
compare "upgrade/inn.conf" "upgrade/inn.conf.ok"
compare "upgrade/newsfeeds" "upgrade/newsfeeds.ok"
compare "upgrade/readers.conf" "upgrade/readers.conf.ok"

if [ -f "upgrade/inn-secrets.conf" ]; then
    printcount "ok"
else
    printcount "not ok"
fi

if [ ! -e "upgrade/overview.fmt" ] && [ -e "upgrade/overview.fmt.OLD" ]; then
    printcount "ok"
else
    printcount "not ok"
fi

# Move inn.conf back and run it again in file mode.
# Also move obsolete files back.
mv -f "upgrade/inn.conf.OLD" "upgrade/inn.conf"
mv -f "upgrade/overview.fmt.OLD" "upgrade/overview.fmt"
mv -f "upgrade/sasl.conf.OLD" "upgrade/sasl.conf"
run "-f" "upgrade/inn.conf"
compare "upgrade/inn.conf.OLD" "upgrade/inn.conf.bad"
compare "upgrade/inn.conf" "upgrade/inn.conf.ok"

if [ -e "upgrade/overview.fmt" ] && [ ! -e "upgrade/overview.fmt.OLD" ]; then
    printcount "ok"
else
    printcount "not ok"
fi

# Run innupgrade on the good file and make sure that it doesn't change
# anything.
run "-f" "upgrade/inn.conf"
compare "upgrade/inn.conf.OLD" "upgrade/inn.conf.bad"
compare "upgrade/inn.conf" "upgrade/inn.conf.ok"

# Clean up.
mv -f "upgrade/incoming.conf.bad" "upgrade/incoming.conf"
mv -f "upgrade/inn.conf.bad" "upgrade/inn.conf"
mv -f "upgrade/newsfeeds.bad" "upgrade/newsfeeds"
mv -f "upgrade/readers.conf.bad" "upgrade/readers.conf"
rm -f "upgrade/incoming.conf.OLD" "upgrade/inn.conf.OLD"
rm -f "upgrade/newsfeeds.OLD" "upgrade/readers.conf.OLD"
rm -f "upgrade/inn-secrets.conf"
rm -f "upgrade/imapfeed" "upgrade/imapfeed.OLD" "upgrade/imapfeed.8"
