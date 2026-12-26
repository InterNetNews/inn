#!/usr/bin/env perl
#
# A posting error must be reported even if the server closes its socket.

use strict;
use warnings;
use File::Spec;
use File::Temp qw(tempdir);
use IO::Socket::INET;
use POSIX qw(_exit);

my $build = $ENV{C_TAP_BUILD} || (-d 'tests/clients' ? 'tests' : '.');
my $inews = File::Spec->rel2abs("$build/../frontends/inews");
my $work = tempdir(CLEANUP => 1);
my $listener = IO::Socket::INET->new(
    LocalAddr => '127.0.0.1', Listen => 1, Proto => 'tcp',
) or die "listen: $!";
my $port = $listener->sockport;
$ENV{INNCONF} = "$work/inn.conf";
$ENV{NNTPSERVER} = '127.0.0.1';

sub write_file {
    my ($name, $data) = @_;
    open(my $out, '>', "$work/$name") or die "open $name: $!";
    print {$out} $data or die "write $name: $!";
    close($out) or die "close $name: $!";
}
write_file('inn.conf', <<"END_CONFIG");
domain: example.invalid
mta: "/usr/sbin/sendmail %s"
hismethod: hisv6
enableoverview: false
localmaxartsize: 0
server: 127.0.0.1
pathnews: "$work"
END_CONFIG

my $number = 0;

sub check {
    my ($ok, $label) = @_;
    $number++;
    print($ok ? 'ok' : 'not ok', " $number - $label\n");
}

sub command {
    my ($server, $expected) = @_;
    my $line = <$server>;
    defined $line or die "expected $expected, received EOF\n";
    $line eq "$expected\r\n"
      or die "expected $expected, received $line";
}

print "1..4\n";
for my $early (0, 1) {
    my $body = $early ? (('x' x 990) . "\n") x 4300 : "Body.\n";
    write_file(
        'article', "From: Reader <reader\@example.invalid>\n"
          . "Newsgroups: example.test\nSubject: test\n\n$body",
    );
    my $pid = fork();
    defined $pid or die "fork: $!";
    if ($pid == 0) {
        close $listener;
        $SIG{PIPE} = 'DEFAULT';
        open(STDOUT, '>', "$work/output") or die "open output: $!";
        open(STDERR, '>', "$work/errors") or die "open errors: $!";
        alarm 15;
        exec($inews, '-h', '-P', '-S', '-p', $port, "$work/article")
          or _exit(127);
    }
    my $error = '';
    eval {
        local $SIG{ALRM} = sub { die "timed out waiting for inews\n" };
        alarm 15;
        my $server = $listener->accept or die "accept: $!";
        $server->autoflush(1);
        print {$server} "200 test server ready\r\n";
        command($server, 'mode reader');
        print {$server} "200 posting allowed\r\n";
        command($server, 'post');
        print {$server} "340 send article\r\n";
        my $line;

        while (defined($line = <$server>)) {
            last if $early ? $line eq "\r\n" : $line eq ".\r\n";
        }
        defined $line or die "article ended at EOF\n";
        if (!$early) {
            print {$server} "240 article received\r\n";
            command($server, 'quit');
            print {$server} "205 closing connection\r\n";
        }
        close $server or die "close server: $!";
        waitpid($pid, 0) == $pid or die "waitpid: $!";
        alarm 0;
    };
    $error = $@;
    if ($error) {
        alarm 0;
        kill 'KILL', $pid;
        waitpid($pid, 0);
        die $error;
    }
    my $status = $?;
    open(my $errors, '<', "$work/errors") or die "open errors: $!";
    my $diagnostic = do { local $/; <$errors> };
    close($errors) or die "close errors: $!";
    if ($early) {
        check($status == (1 << 8), 'broken posting connection exits with 1');
        check(
            scalar($diagnostic =~ /inews: cannot send article to server:/),
            'broken posting connection reports the write error',
        );
    } else {
        check($status == 0, 'successful post exits with 0');
        check($diagnostic eq '', 'successful post has no diagnostic');
    }
    print "# wait status $status\n" if $status != ($early ? 1 << 8 : 0);
    print "# $_\n" for split(/\n/, $diagnostic);
}
close $listener or die "close listener: $!";
