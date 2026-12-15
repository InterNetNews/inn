#! /usr/bin/env perl
#
# Test suite for INN::Utils::Syslog: the text Sys::Syslog passes to the C
# library in native mode.  On illumos (where $^O is "solaris"), syslog(3C)
# appends a newline of its own, so fix_newline() must remove the newline
# Sys::Syslog appends; elsewhere the message must not change.  The calls to
# the C library are replaced by stubs that record the message.

use strict;
use warnings;

my $module;
my $source = $ENV{C_TAP_SOURCE} || '.';
for my $dir ("$source/..", '..', '../..', '.') {
    if (-r "$dir/perl/INN/Utils/Syslog.pm") {
        $module = "$dir/perl/INN/Utils/Syslog.pm";
        last;
    }
}
die "cannot find perl/INN/Utils/Syslog.pm\n" unless $module;

my $loaded = eval { require Sys::Syslog; 1 };

# On illumos, a Sys::Syslog without syslog_xs would silently bring the
# newlines back, so report it instead of skipping.
if ($loaded && $^O eq 'solaris' && !defined &Sys::Syslog::syslog_xs) {
    print "1..1\nnot ok 1 - Sys::Syslog has no syslog_xs to wrap\n";
    exit 0;
}

my $native
  = $loaded
  && defined &Sys::Syslog::syslog_xs
  && eval { Sys::Syslog::setlogsock('native'); 1 };
if (!$native) {
    print "1..0 # skip Sys::Syslog without the native mechanism\n";
    exit 0;
}

my @sent;
{
    no warnings qw(once redefine);    ##  no critic (ProhibitNoWarnings)
    *Sys::Syslog::openlog_xs = sub { return };
    *Sys::Syslog::closelog_xs = sub { return };
    *Sys::Syslog::syslog_xs = sub { push(@sent, $_[1]); return };
}

require $module;

# Log the arguments and return what reached the C library, with newlines
# shown as \n.
sub sent {
    @sent = ();
    Sys::Syslog::syslog(@_);
    my $text = join('|', @sent);
    $text =~ s/\n/\\n/g;
    return $text;
}

my $n = 0;

sub check {
    my ($got, $expected, $name) = @_;
    $n++;
    if ($got eq $expected) {
        print "ok $n - $name\n";
    } else {
        print "not ok $n - $name\n# got: $got\n# expected: $expected\n";
    }
    return;
}

print "1..6\n";
Sys::Syslog::openlog('syslog-test', 'pid', 'news');

{
    local $^O = 'linux';
    INN::Utils::Syslog::fix_newline();
}
check(sent('notice', '%s', 'other'), 'other\n', 'other systems unchanged');

{
    local $^O = 'solaris';
    INN::Utils::Syslog::fix_newline();
    INN::Utils::Syslog::fix_newline();
}
check(sent('notice', '%s', 'starting'), 'starting', 'added newline removed');
check(sent('notice', "%s\n", 'one'), 'one', 'newline of the format removed');
check(sent('notice', "%s\n", "two\n"), 'two', 'all trailing newlines removed');
check(
    sent('notice', '%s', "three\n"), 'three',
    'newline of the argument removed',
);
check(sent('notice', '%s', "a\nb"), 'a\nb', 'inner newline kept');

Sys::Syslog::closelog();
