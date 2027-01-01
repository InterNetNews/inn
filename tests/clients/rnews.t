#!/usr/bin/env perl
#
# Check spooling, retry logging and rejected articles with a local NNTP peer.

use strict;
use warnings;
use File::Temp qw(tempdir);
use IO::Socket::INET;
use POSIX qw(_exit);

my $build = $ENV{C_TAP_BUILD} || (-d 'tests/clients' ? 'tests' : '.');
my $rnews = "$build/clients/rnews-test";
my $work = tempdir(CLEANUP => 1);
my $incoming = "$work/incoming";
mkdir $incoming or die "mkdir incoming: $!";
mkdir "$incoming/bad" or die "mkdir bad: $!";
my $listener = IO::Socket::INET->new(
    LocalAddr => '127.0.0.1', Listen => 1, Proto => 'tcp',
) or die "listen: $!";
my $port = $listener->sockport;
$ENV{INNCONF} = "$work/inn.conf";
delete $ENV{UU_MACHINE};

sub write_file {
    my ($name, $data) = @_;
    open(my $out, '>', $name) or die "open $name: $!";
    print {$out} $data or die "write $name: $!";
    close($out) or die "close $name: $!";
}

sub read_file {
    my ($name) = @_;
    open(my $in, '<', $name) or die "open $name: $!";
    my $data = do { local $/; <$in> };
    close($in) or die "close $name: $!";
    return $data;
}

write_file($ENV{INNCONF}, <<"END_CONFIG");
domain: example.invalid
mta: "/usr/sbin/sendmail %s"
hismethod: hisv6
enableoverview: false
pathnews: "$work"
pathincoming: "$incoming"
END_CONFIG
my $article = <<'END_ARTICLE';
Path: feed!example
From: reader@example.invalid
Newsgroups: example.test
Message-ID: <spool@example.invalid>
Subject: spool test
Date: Sun, 27 Dec 2026 12:00:00 +0000

Article body.
END_ARTICLE
write_file("$work/article", $article);

my $number = 0;

sub check {
    my ($ok, $label) = @_;
    $number++;
    print($ok ? 'ok' : 'not ok', " $number - $label\n");
}

# Refuse a connection to force spooling, accept one article, or expect none
# because rnews keeps the batch, and report what rnews logged.  The test build
# sends notices to standard output and warnings to standard error.
sub run_rnews {
    my ($mode, @args) = @_;
    my $pid = fork();
    defined $pid or die "fork: $!";
    if ($pid == 0) {
        close $listener;
        open(STDIN, '<', "$work/article") or die "open article: $!";
        open(STDOUT, '>', "$work/log") or die "open log: $!";
        open(STDERR, '>&', \*STDOUT) or die "dup log: $!";
        alarm 15;
        exec($rnews, '-r', '127.0.0.1', '-P', $port, @args) or _exit(127);
    }
    my $received = '';
    my $status;
    eval {
        local $SIG{ALRM} = sub { die "timed out waiting for rnews\n" };
        alarm 15;
        my $peer = $listener->accept or die "accept: $!";
        $peer->autoflush(1);
        if ($mode eq 'spool') {
            print {$peer} "400 try later\r\n";
        } else {
            print {$peer} "200 ready\r\n";
            my $line = <$peer>;
            if (defined $line
                && $line eq "ihave <spool\@example.invalid>\r\n")
            {
                print {$peer} "335 send it\r\n";
                while (defined($line = <$peer>)) {
                    last if $line eq ".\r\n";
                    $line =~ s/\r\n\z/\n/;
                    $received .= $line;
                }
                print {$peer} $mode eq 'reject'
                  ? "437 rejected\r\n"
                  : "235 accepted\r\n";
                $line = <$peer>;
            }
            if (defined $line && $line eq "quit\r\n") {
                print {$peer} "205 bye\r\n";
            } elsif ($mode ne 'keep') {
                die "expected QUIT\n";
            }
        }
        close $peer or die "close peer: $!";
        waitpid($pid, 0) == $pid or die "waitpid: $!";
        $status = $?;
        alarm 0;
    };
    my $error = $@;
    if ($error) {
        alarm 0;
        kill 'KILL', $pid;
        waitpid($pid, 0);
        die $error;
    }
    die "rnews failed with status $status\n" if $status != 0;
    return ($received, read_file("$work/log"));
}

sub files {
    my ($dir) = @_;
    opendir(my $dh, $dir) or die "open $dir: $!";
    my @files = grep { -f "$dir/$_" } readdir $dh;
    closedir $dh or die "close $dir: $!";
    return @files;
}

print "1..40\n";
run_rnews('spool');
my @spooled = files($incoming);
check(
    @spooled == 1 && scalar($spooled[0] =~ /^rnews.{6}\z/),
    'a batch without a host gets a visible rnews prefix',
);
my ($received, $log) = run_rnews('accept', '-U');
check($received eq $article, 'retry sends the complete article');
check(scalar($log =~ /offered \S+ rnews$/m), 'retry logs the file prefix');
check(!files($incoming), 'retry removes the accepted article');

{
    local $ENV{UU_MACHINE} = 'feed';
    run_rnews('spool');
}
@spooled = files($incoming);
check(
    @spooled == 1 && scalar($spooled[0] =~ /^feed.{6}\z/),
    'a batch from UUCP keeps the host name',
);
($received, $log) = run_rnews('accept', '-U');
check(
    $received eq $article && scalar($log =~ /offered \S+ feed$/m),
    'retry recovers the saved UUCP host',
);

run_rnews('spool');
($received, $log) = run_rnews('accept', '-U', '-h', '');
check(
    $received eq $article && $log !~ /offered /,
    'an empty -h suppresses offer logging on retry',
);

run_rnews('spool', '-h', 'upstream');
@spooled = files($incoming);
check(
    @spooled == 1 && scalar($spooled[0] =~ /^upstream.{6}\z/),
    '-h sets the host name for the saved batch',
);
($received, $log) = run_rnews('accept', '-U', '-h', 'local');
check(
    $received eq $article && scalar($log =~ /offered \S+ local$/m),
    'an explicit -h overrides the file prefix on retry',
);

run_rnews('reject', '-b');
my @bad = files("$incoming/bad");
check(
    @bad == 1 && scalar($bad[0] =~ /^rnews.{6}\z/),
    'a rejected article gets a visible rnews prefix',
);
check(
    @bad == 1 && read_file("$incoming/bad/$bad[0]") eq $article,
    'the rejected article is complete',
);

# A writer reserves a visible name just before renaming the finished
# article over it.  A retry during that interval must leave it alone.
write_file("$incoming/.123456", $article);
write_file("$incoming/nnrpd123456", '');
($received, $log) = run_rnews('accept', '-U');
check(
    $received eq '' && -f "$incoming/nnrpd123456",
    'retry leaves an empty reservation alone',
);
rename("$incoming/.123456", "$incoming/nnrpd123456") or die "rename: $!";
($received, $log) = run_rnews('accept', '-U');
check(
    $received eq $article && !files($incoming),
    'the next retry sends the finished article',
);

for my $host ('.feed', 'feed/one') {
    if ($host eq '.feed') {
        local $ENV{UU_MACHINE} = $host;
        run_rnews('spool');
    } else {
        run_rnews('spool', '-h', $host);
    }
    @spooled = files($incoming);
    check(
        @spooled == 1 && scalar($spooled[0] =~ /^rnews.{6}\z/),
        "use a visible local name for $host",
    );
    ($received, $log) = run_rnews('accept', '-U');
    check($received eq $article, "retry sends the article from $host");
}

# A batch header without a command must not start an unpacker.  Keep
# both the original header and the article for a later retry.
for my $ending ("\n", "\r\n") {
    my $eol = $ending eq "\n" ? 'LF' : 'CRLF';
    for my $header ('#!', '#! ', '#!  foo', '#! /') {
        my $batch = $header . $ending . $article;
        write_file("$work/article", $batch);
        ($received, $log) = run_rnews('keep');
        check(
            $received eq ''
              && scalar($log =~ /bad_format unknown command \Q$header\E\r?$/m),
            "refuse '$header' with $eol",
        );
        @spooled = files($incoming);
        check(
            @spooled == 1 && read_file("$incoming/$spooled[0]") eq $batch,
            "keep the complete batch for '$header' with $eol",
        );
        unlink(map { "$incoming/$_" } @spooled);
    }
}

# A batch cut inside a command line, or with a wrong count, must not keep
# rnews -U from sending the other files.
for my $batch ('#', '#! rnews 1', "#! rnews 2147483647\nshort\n") {
    my ($command) = split(/\n/, $batch);
    write_file("$incoming/cut123456", $batch);
    write_file("$incoming/nnrpd123456", $article);
    ($received, $log) = run_rnews('accept', '-U');
    check(
        $received eq $article && !files($incoming),
        "'$command' does not stop the retry",
    );
    check(scalar($log =~ /cut123456/), "'$command' is reported");
}

# A compressed batch which ends inside a command.  The unpacker may have
# failed, so the file must be kept.
my $compressed = pack('H*',
    '1f8b08000000000002ff53565428ca4b2d2f56300400b219c2570a000000'
);
write_file("$incoming/cut123456", $compressed);
write_file("$incoming/nnrpd123456", $article);
($received, $log) = run_rnews('accept', '-U');
check(
    $received eq $article && join(' ', files($incoming)) eq 'cut123456',
    'a cut batch from an unpacker is kept and does not stop the retry',
);
