package ReaderTest;

use strict;
use warnings;
use Exporter;
use IO::Socket::INET;

our @ISA = qw(Exporter);
our @EXPORT_OK = qw(expect_reply reader_session write_file);

sub write_file {
    my ($file, $text) = @_;
    open(my $out, '>', $file) or die "open $file: $!";
    print {$out} $text or die "write $file: $!";
    close($out) or die "close $file: $!";
}

# Give nnrpd a connected socket as inetd would and reap it after the dialogue.
sub reader_session {
    my ($root, $config, $exit_code, $dialogue, @args) = @_;
    write_file('readers.conf', $config);
    my $listener = IO::Socket::INET->new(
        LocalAddr => '127.0.0.1', Listen => 1, Proto => 'tcp',
    ) or die "listen: $!";
    my $client = IO::Socket::INET->new(
        PeerAddr => '127.0.0.1', PeerPort => $listener->sockport,
        Proto    => 'tcp', Timeout        => 10,
    ) or die "connect: $!";
    my $server = $listener->accept or die "accept: $!";
    my $pid = fork();
    defined $pid or die "fork: $!";
    if ($pid == 0) {
        close $client;
        close $listener;
        open(STDIN, '<&', $server) or die "dup stdin: $!";
        open(STDOUT, '>&', $server) or die "dup stdout: $!";
        open(STDERR, '>&', $server) or die "dup stderr: $!";
        close $server;
        alarm 15;
        exec "$root/nnrpd/nnrpd", '-n', @args, '-c', './readers.conf';
        die "exec nnrpd: $!";
    }
    close $server;
    close $listener;
    $client->autoflush(1);
    local $SIG{ALRM} = sub { die "timed out waiting for nnrpd\n" };
    local $SIG{PIPE} = 'IGNORE';
    eval {
        alarm 15;
        $dialogue->($client, $pid);
    };
    my $error = $@;
    alarm 0;
    close $client;
    my $status;
    eval {
        alarm 5;
        waitpid($pid, 0) == $pid or die "waitpid: $!";
        $status = $?;
    };
    $error .= $@;
    alarm 0;
    if (!defined $status) {
        kill 'KILL', $pid;
        waitpid($pid, 0);
    } elsif ($status != ($exit_code << 8)) {
        $error .= "nnrpd wait status $status (expected exit $exit_code)\n";
    }
    return $error;
}

sub expect_reply {
    my ($client, $expected) = @_;
    my $reply = <$client>;
    defined $reply or die "expected $expected, received EOF\n";
    $reply =~ s/\r\n\z// or die "unterminated NNTP reply\n";
    $reply =~ $expected or die "expected $expected, received '$reply'\n";
}

1;
