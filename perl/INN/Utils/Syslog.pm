##
##  Perl module for the INN scripts that log through Sys::Syslog.
##
package INN::Utils::Syslog;

use strict;
use warnings;

our $VERSION = '1.0';

my $fixed = 0;

##
##  On illumos and Solaris, syslog(3C) appends a newline whenever its format
##  does not end in one, and Sys::Syslog sends every message in native mode as
##  syslog(priority, "%s", message) with the newline Sys::Syslog has already
##  appended, so the message reaches syslogd with two.  The noeol option of
##  Sys::Syslog would avoid the first one, but in native mode it subtracts
##  one from the options passed to openlog(3C), which drops LOG_PID.  Remove
##  the trailing newlines just before the message reaches the C library, so
##  that it ends with the single one the C library adds.
##  Other systems and transports are left alone.
##
sub fix_newline {
    return if $fixed or $^O ne 'solaris';
    return if not defined &Sys::Syslog::syslog_xs;
    my $syslog_xs = \&Sys::Syslog::syslog_xs;
    no warnings 'redefine';    ##  no critic (ProhibitNoWarnings)
    *Sys::Syslog::syslog_xs = sub {
        my ($priority, $message) = @_;
        $message =~ s/\n+\z//;
        return $syslog_xs->($priority, $message);
    };
    $fixed = 1;
    return;
}

##  That's all.
1;

__END__

=encoding utf-8

=for stopwords InterNetNews illumos newline noeol rsyslog syslog syslogd Solaris

=head1 NAME

INN::Utils::Syslog - Help INN scripts log through Sys::Syslog

=head1 DESCRIPTION

This Perl module works around a problem of Sys::Syslog on some systems, so
that the messages logged by INN scripts look like the messages of the rest of
INN.

=head1 INTERFACE

=over 4

=item fix_newline()

Makes sure that each message sent with the syslog() function of Sys::Syslog
reaches syslogd with a single trailing newline, also when the message itself
ends in one.  On illumos and Solaris systems, the C library adds a newline to
the one Sys::Syslog has already appended, and B<rsyslog> with its default
settings writes C<#012> at the end of each line.  The C<noeol> option of
Sys::Syslog does not help there, because it drops the process ID from the
logged lines.

Call this function after loading Sys::Syslog.  It changes nothing on other
systems, nor for messages that Sys::Syslog does not pass to the C library.
Calling it again has no effect.

=back

=head1 HISTORY

Written for InterNetNews.

=head1 SEE ALSO

perl(1), Sys::Syslog(3pm), syslog(3).

=cut
