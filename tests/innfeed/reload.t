#! /usr/bin/env perl
# Check peer restoration and reloads during innfeed shutdown.

use strict;
use warnings;
use File::Path qw(make_path);
use File::Spec;
use File::Temp qw(tempdir);
use IO::Select;
use IO::Socket::INET;
use POSIX qw(_exit);

my $build = $ENV{C_TAP_BUILD} || (-d 'tests/innfeed' ? 'tests' : '.');
my $innfeed = File::Spec->rel2abs("$build/../innfeed/innfeed");
my $root = tempdir(CLEANUP => 1);
my $number = 0;

sub write_file {
    my ($path, $data) = @_;
    open(my $out, '>', $path) or die "open $path: $!";
    print {$out} $data or die "write $path: $!";
    close($out) or die "close $path: $!";
}

sub read_file {
    my ($path) = @_;
    return '' unless -f $path;
    open(my $in, '<', $path) or die "open $path: $!";
    my $data = do { local $/; <$in> };
    close($in) or die "close $path: $!";
    return $data;
}

sub server {
    my $socket = IO::Socket::INET->new(
        LocalAddr => '127.0.0.1', Listen => 2, Proto => 'tcp',
    ) or die "listen: $!";
    return $socket;
}

sub expect {
    my ($peer, $command) = @_;
    my $line = <$peer>;
    defined $line or die "expected $command, received EOF\n";
    $line eq "$command\r\n" or die "expected $command, received $line";
}

sub greet {
    my ($server) = @_;
    my $peer = $server->accept or die "accept: $!";
    $peer->autoflush(1);
    print {$peer} "200 test peer ready\r\n";
    expect($peer, 'MODE STREAM');
    print {$peer} "203 streaming enabled\r\n";
    return $peer;
}

sub offer {
    my ($input, $peer, $label, $hold_reply) = @_;
    print {$input} "article <$label\@example.org> feed\n";
    expect($peer, "CHECK <$label\@example.org>");
    print {$peer} "438 <$label\@example.org>\r\n" unless $hold_reply;
}

sub finish_peer {
    my ($peer) = @_;
    print {$peer} "205 closing\r\n";
    my $line = <$peer>;
    !defined($line) or die "expected EOF, received $line";
    close($peer) or die "close peer: $!";
}

sub run_case {
    my ($mode) = @_;
    my $work = "$root/$mode";
    my $from_file
      = $mode eq 'file'
      || $mode eq 'file-arg'
      || $mode eq 'file-stdin';
    my $reload = $mode ne 'eof' && $mode ne 'term';
    make_path(map { "$work/$_" }
        qw(etc spool/articles spool/innfeed run log db));
    local $ENV{INNCONF} = "$work/etc/inn.conf";
    write_file($ENV{INNCONF}, <<"END_CONFIG");
domain: example.org
mta: "/usr/sbin/sendmail %s"
hismethod: hisv6
enableoverview: false
pathnews: "$work"
END_CONFIG
    write_file(
        "$work/etc/storage.conf",
        "method trash {\n newsgroups: *\n class: 0\n}\n",
    );
    write_file(
        "$work/spool/articles/article",
"Path: example.org!test\r\nNewsgroups: example.test\r\nSubject: Test\r\n\r\nbody\r\n.\r\n",
    );
    my $commands = "$work/spool/innfeed/commands";
    write_file($commands, '') if $from_file;
    my $old_server = server();
    my $new_server = server();
    my $config = "$work/etc/innfeed.conf";
    my $defaults = <<'END_DEFAULTS';
initial-sleep: 0
initial-connections: 1
max-connections: 1
response-timeout: 30
streaming: true
END_DEFAULTS
    $defaults .= "input-file: \"commands\"\n" if $mode eq 'file';
    $defaults .= "input-file: \"\"\n" if $mode eq 'file-empty';
    my $peer_config = sub {
        my ($server) = @_;
        return
          "peer feed {\n ip-name: 127.0.0.1\n port-number: "
          . $server->sockport . "\n}\n";
    };
    write_file($config, $defaults . $peer_config->($old_server));
    pipe(my $read, my $input) or die "pipe: $!";
    $input->autoflush(1);
    my $pid = fork();
    defined $pid or die "fork: $!";
    if ($pid == 0) {
        close($input);
        close($old_server);
        close($new_server);
        if ($mode eq 'file-stdin') {
            open(STDIN, '+<', $commands) or _exit(126);
        } else {
            open(STDIN, '<&', $read) or _exit(126);
        }
        close($read);
        open(STDOUT, '>', "$work/output") or _exit(126);
        open(STDERR, '>&', STDOUT) or _exit(126);
        $SIG{PIPE} = 'DEFAULT';
        my @args = ('-d', '2');
        push @args, '-y' if $mode eq 'dynamic';
        push @args, 'commands' if $mode eq 'file-arg';
        exec($innfeed, @args) or _exit(127);
    }
    close($read);
    if ($from_file) {
        close($input) or die "close pipe: $!";
        open($input, '>>', $commands) or die "append commands: $!";
        $input->autoflush(1);
    }
    my $status;
    my $ok = eval {
        local $SIG{ALRM} = sub { die "timed out in $mode\n" };
        local $SIG{PIPE} = sub { die "innfeed closed its input\n" };
        alarm 15;
        my $old = greet($old_server);
        offer($input, $old, 'first', $mode eq 'term');
        if ($reload) {
            # Let the refusal finish before closing the backlog, otherwise
            # the replacement may legitimately offer the first article again.
            while (read_file("$work/log/innfeed.log")
                !~ /Cleaning up article .*<first\@example[.]org>/)
            {
                select(undef, undef, undef, 0.01);
            }
            write_file($config, $defaults);
            kill('HUP', $pid) or die "reload: $!";
            expect($old, 'QUIT');

            # With the sole peer still waiting for QUIT, all backlogs have
            # closed. Restore it on another port before allowing that reply.
            write_file($config, $defaults . $peer_config->($new_server));
            kill('HUP', $pid) or die "restore: $!";
            my $new = greet($new_server);
            offer($input, $new, 'restored');
            finish_peer($old);
            offer($input, $new, 'later');
            close($input) or die "close input: $!";

            if ($from_file || $mode eq 'file-empty') {
                kill('TERM', $pid) or die "terminate: $!";
            }
            expect($new, 'QUIT');
            finish_peer($new);
        } else {
            if ($mode eq 'eof') {
                close($input) or die "close input: $!";
            } else {
                kill('TERM', $pid) or die "terminate: $!";
                # Finish the outstanding CHECK so shutdown can send QUIT.
                print {$old} "438 <first\@example.org>\r\n";
            }
            expect($old, 'QUIT');
            kill('HUP', $pid) or die "reload: $!";

            # SIGINT is dispatched after SIGHUP. Wait for its snapshot to
            # confirm that the pending signals were handled before replying.
            kill('INT', $pid) or die "snapshot: $!";
            while (!-s "$work/log/innfeed.snapshot") {
                select(undef, undef, undef, 0.01);
            }
            my $ready = IO::Select->new($old_server);
            !$ready->can_read(0) or die "reload reopened a closing peer\n";
            finish_peer($old);
        }
        waitpid($pid, 0) == $pid or die "waitpid: $!";
        $status = $?;
        alarm 0;
        $status == 0 or die "innfeed exited with status $status\n";
        return 1;
    };
    my $error = $@;
    alarm 0;
    if (!defined $status) {
        kill('KILL', $pid);
        waitpid($pid, 0);
    }
    $number++;
    print($ok ? 'ok' : 'not ok', " $number - $mode\n");
    if (!$ok) {
        my $detail
          = $error
          . read_file("$work/output")
          . read_file("$work/log/innfeed.log");
        $detail =~ s/^/# /gm;
        print $detail;
    }
}

print "1..8\n";
run_case($_)
  for qw(restore dynamic eof term file file-arg file-empty file-stdin);
