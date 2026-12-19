#! /usr/bin/env perl
#
# Test suite for nntpget (backends/nntpget): the -u checkpoint advances only
# after a fully successful transfer and is preserved across a failed one, so
# the next NEWNEWS resumes from the right point.
#
# The test build takes the remote port from inn.conf.  The remote peer
# records each NEWNEWS time and the local peer records the IHAVE exchange.

use strict;
use warnings;

use File::Temp qw(tempdir);
use IO::Socket::INET ();
use POSIX qw(strftime);
use Socket qw(SHUT_WR);

$| = 1;

my $build = $ENV{C_TAP_BUILD} || (-d 'tests/clients' ? 'tests' : '.');
my $nntpget = "$build/clients/nntpget-test";
die "cannot find $nntpget\n" unless -x $nntpget;

my $sock = IO::Socket::INET->new(
    LocalAddr => '127.0.0.1',
    LocalPort => 0,
    Listen    => 5,
    Proto     => 'tcp',
) or die "cannot listen on 127.0.0.1: $!\n";
my $port = $sock->sockport;
my $tmp = tempdir(CLEANUP => 1);
my $user = getpwuid(POSIX::getuid());
my $group = getgrgid(POSIX::getgid());

open(my $conf, '>', "$tmp/inn.conf")
  or die "cannot write $tmp/inn.conf: $!\n";
print {$conf} <<"EOF";
domain:          nntpget.test
mta:             "/usr/sbin/sendmail -oi -oem %s"
hismethod:       hisv6
enableoverview:  false
server:          127.0.0.1
port:            $port
pathnews:        "$tmp"
pathtmp:         "$tmp"
pathrun:         "$tmp"
pathhistory:     "$tmp"
runasuser:       "$user"
runasgroup:      "$group"
EOF
close($conf) or die "cannot write $tmp/inn.conf: $!\n";
$ENV{INNCONF} = "$tmp/inn.conf";

# Distinct epochs, all formatted from the epoch so the test never hard-codes a
# date string.  T1 is the server's clock on the clean run and becomes the
# checkpoint; T2 is the clock on the failing run and must never be stored.
my $m0 = 1_600_000_000;    # initial checkpoint time, before the first run
my $t1 = 1_767_225_600;    # 2026-01-01 00:00:00 UTC
my $t2 = 1_770_000_000;    # later; offered but not kept
my $date_cmd = sub { my ($t) = @_; strftime('%Y%m%d%H%M%S', gmtime($t)) };
my $since = sub { my ($t) = @_; strftime('%Y%m%d %H%M%S GMT', gmtime($t)) };

my @ids = ('<art1@nntpget.test>', '<art2@nntpget.test>');

sub getcmd {
    my ($c) = @_;
    my $line = <$c>;
    return unless defined $line;
    $line =~ s/\r?\n\z//;
    return $line;
}

sub append {
    my ($file, $text) = @_;
    open(my $fh, '>>', $file) or die "cannot append to $file: $!\n";
    print {$fh} $text;
    close($fh) or die "cannot append to $file: $!\n";
    return;
}

sub send_article {
    my ($c, $id) = @_;
    print $c "220 0 $id article\r\n";
    print $c "Path: test.invalid!not-for-mail\r\n";
    print $c "From: Tester <tester\@nntpget.test>\r\n";
    print $c "Newsgroups: fu.test\r\n";
    print $c "Subject: nntpget test\r\n";
    print $c "Message-ID: $id\r\n";
    print $c "\r\n";
    print $c "Body of $id.\r\n";
    print $c ".\r\n";
    return;
}

sub serve_remote {
    my ($c, $tag) = @_;
    print $c "200 nntpget test server ready\r\n";
    while (defined(my $line = getcmd($c))) {
        if ($line =~ /^mode\s+reader$/i) {
            print $c "200 reader mode\r\n";
        } elsif ($line =~ /^date$/i) {
            return if $tag eq 'eof';
            if ($tag eq '4') {
                # Run 4: the server does not implement DATE.
                print $c "500 command not recognized\r\n";
            } elsif ($tag eq '5') {
                # Run 5: a timestamp token longer than the 14 digits RFC 3977
                # allows, whose first 14 digits are a valid date.
                print $c '111 ' . $date_cmd->($t1) . "99\r\n";
            } elsif ($tag eq '6') {
                # Run 6: a valid 14-digit timestamp followed by text, which
                # the client must accept, using only the timestamp.
                print $c '111 ' . $date_cmd->($t1) . " GMT\r\n";
            } else {
                my $t = $tag eq '2' ? $t2 : $t1;
                print $c '111 ' . $date_cmd->($t) . "\r\n";
            }
        } elsif ($line =~ /^newnews\s+\S+\s+(.+)$/i) {
            append("$tmp/newnews", "$1\n");
            # Cross a second boundary after receiving NEWNEWS so that a
            # checkpoint taken at write time will be too late.
            if ($tag eq '4') {
                append("$tmp/received", time . "\n");
                sleep 1;
            }
            print $c "230 list of new articles follows\r\n";
            # The third run only needs to reveal the NEWNEWS time in use.
            if ($tag ne '3') {
                print $c "$_\r\n" for @ids;
            }
            print $c ".\r\n";
        } elsif ($line =~ /^article\s+(\S+)$/i) {
            my $id = $1;
            if ($tag eq 'verbose') {
                # The progress write fails before the first article line.
                # Withhold the body and check that the client disconnects.
                print $c "220 0 $id article\r\n";
                my $cmd = getcmd($c);
                append("$tmp/remote.$tag", defined($cmd) ? "$cmd\n" : "EOF\n");
                return;
            }
            if ($tag eq 'abort' || $tag eq 'settled') {
                print $c "430 no such article\r\n";
            } elsif (($tag eq '2' && $id eq $ids[1]) || $tag eq 'fetch') {
                print $c "403 archive server unavailable\r\n";
            } else {
                send_article($c, $id);
            }
        } elsif ($line =~ /^quit$/i) {
            print $c "205 closing connection\r\n";
            return;
        } else {
            print $c "500 unknown command\r\n";
        }
    }
    return;
}

# Record the whole exchange, including any QUIT sent as article data.
sub serve_local {
    my ($c, $tag) = @_;
    my $closed = 0;
    print $c "200 local server ready\r\n";
    while (defined(my $line = getcmd($c))) {
        append("$tmp/local.$tag", "$line\n");
        if (($tag eq 'unanswered' && $line =~ /^IHAVE /)
            || ($tag eq 'noack' && $line eq '.'))
        {
            # Give the client EOF but keep reading to catch a stray QUIT.
            shutdown($c, SHUT_WR) or die "cannot shut down socket: $!\n";
            $closed = 1;
        } elsif ($tag eq 'settled' && $line eq "IHAVE $ids[1]") {
            print $c "435 already have it\r\n";
        } elsif ($line =~ /^IHAVE /) {
            print $c (
                $tag eq 'initial' ? "436 try later\r\n" : "335 send it\r\n");
        } elsif ($line eq '.' && $tag eq 'settled') {
            print $c "437 empty article\r\n";
        } elsif ($line eq '.') {
            print $c (
                $tag eq 'final'
                ? "403 unavailable\r\n"
                : "436 try later\r\n"
            );
        } elsif ($line eq 'QUIT') {
            print $c "205 closing connection\r\n" unless $closed;
            return;
        }
    }
    return;
}

# Give each invocation its own peers so a failed connection cannot shift
# subsequent tests to a different script.
sub start_peer {
    my ($listener, $handler, $tag) = @_;
    my $pid = fork;
    die "cannot fork: $!\n" unless defined $pid;
    if ($pid == 0) {
        $SIG{PIPE} = 'IGNORE';
        alarm 30;
        my $c = $listener->accept or POSIX::_exit(1);
        $c->autoflush(1);
        $handler->($c, $tag);
        close($c);
        POSIX::_exit(0);
    }
    return $pid;
}

my $local;

sub run_nntpget {
    my ($checkpoint, $tag, @options) = @_;
    my $out = "$tmp/stdout.$tag";
    my @peers = (start_peer($sock, \&serve_remote, $tag));
    if ((grep { $_ eq '-o' } @options) && $tag ne 'nolocal') {
        push(@peers, start_peer($local, \&serve_local, $tag));
    }

    # With no checkpoint, supply one ID and keep the producer open while
    # waiting for the client.  There is no reader for its retry output.
    my ($input, $producer);
    if (defined $checkpoint) {
        push(@options, '-u', $checkpoint);
    } else {
        pipe($input, $producer) or die "cannot create input pipe: $!\n";
        my $line = "$ids[0]\n";
        syswrite($producer, $line) == length($line)
          or die "cannot supply a Message-ID: $!\n";
    }
    my $kid = fork;
    die "cannot fork: $!\n" unless defined $kid;
    if ($kid == 0) {
        if (defined $checkpoint) {
            open(STDOUT, '>', $out) or POSIX::_exit(126);
        } else {
            close($producer);
            open(STDIN, '<&', $input) or POSIX::_exit(126);
            pipe(my $reader, my $writer) or POSIX::_exit(126);
            close($reader);
            open(STDOUT, '>&', $writer) or POSIX::_exit(126);
        }
        open(STDERR, '>', "$tmp/stderr.$tag") or POSIX::_exit(126);
        exec($nntpget, @options, '127.0.0.1')
          or POSIX::_exit(127);
    }
    my $status;
    for (1 .. 200) {
        last
          if waitpid($kid, POSIX::WNOHANG()) == $kid
          and defined($status = $?);
        ## no critic (ProhibitSleepViaSelect)
        select(undef, undef, undef, 0.1);
        ## use critic
    }
    if (!defined $status) {
        kill('KILL', $kid);
        waitpid($kid, 0);
    }
    for my $peer (@peers) {
        waitpid($peer, 0) == $peer && $? == 0
          or die "peer failed on run $tag (status $?)\n";
    }
    return ('timeout', '') unless defined $status;
    return (
        ($status & 127) ? 'signal ' . ($status & 127) : $status >> 8,
        slurp($out),
    );
}

sub slurp {
    my ($file) = @_;
    open(my $fh, '<', $file) or return '';
    local $/;
    my $content = <$fh>;
    close($fh);
    return $content;
}

sub has_bare_id {
    my ($text, $id) = @_;
    return scalar grep { $_ eq $id } split(/\n/, $text);
}

my $n = 0;

sub check {
    my ($ok, $name, $diag) = @_;
    $n++;
    print(($ok ? 'ok' : 'not ok') . " $n - $name\n");
    if (!$ok && defined $diag) {
        print "# $_\n" for grep { /\S/ } split(/\n/, $diag);
    }
    return;
}

my $checkpoint = "$tmp/checkpoint";
append($checkpoint, "start\n");
utime($m0, $m0, $checkpoint) or die "cannot set checkpoint time: $!\n";

my $plan = 35;
print "1..$plan\n";

# Run 1: a clean transfer.
my ($st1, $out1) = run_nntpget($checkpoint, 1);
my $err1 = slurp("$tmp/stderr.1");
check($st1 eq '0', 'clean run exits 0', "status $st1\nstderr: $err1");
my $mtime1 = (stat $checkpoint)[9];
check(
    defined($mtime1) && $mtime1 == $t1,
    'clean run advances the checkpoint to the server time',
    "mtime " . (defined($mtime1) ? $mtime1 : 'undef') . ", want $t1",
);
check(
    index($out1, "Body of $ids[0].") >= 0
      && index($out1, "Body of $ids[1].") >= 0,
    'clean run writes both article bodies to stdout', $out1,
);
check(
    !has_bare_id($out1, $ids[0]) && !has_bare_id($out1, $ids[1]),
    'clean run writes no bare Message-ID among the article data', $out1,
);

# Run 2: the second article fails with 403.
my ($st2, $out2) = run_nntpget($checkpoint, 2);
my $err2 = slurp("$tmp/stderr.2");
check($st2 eq '1', 'failed run exits 1', "status $st2\nstderr: $err2");
my $mtime2 = (stat $checkpoint)[9];
check(
    defined($mtime2) && $mtime2 == $t1,
    'failed run leaves the checkpoint unchanged',
    "mtime " . (defined($mtime2) ? $mtime2 : 'undef') . ", want $t1",
);
check(
    index($out2, "Body of $ids[0].") >= 0
      && !has_bare_id($out2, $ids[1]),
    'failed run writes no bare retry Message-ID to stdout', $out2,
);

# Run 3: reveal the NEWNEWS time now in use.
my ($st3) = run_nntpget($checkpoint, 3);
my @newnews = split(/\n/, slurp("$tmp/newnews"));
check(
    $st3 eq '0'
      && @newnews == 3
      && $newnews[1] eq $since->($t1)
      && $newnews[2] eq $since->($t1),
    'NEWNEWS resumes from the stored server time after success and failure',
    join(
        "\n", "status $st3", 'NEWNEWS since:', @newnews,
        'want ' . $since->($t1),
    ),
);

# Run 4: without DATE, save the local time before NEWNEWS.
my $checkpoint4 = "$tmp/checkpoint4";
append($checkpoint4, "start\n");
utime($m0, $m0, $checkpoint4) or die "cannot set checkpoint time: $!\n";
my $start4 = time;
my ($st4, undef) = run_nntpget($checkpoint4, 4);
my $received = slurp("$tmp/received");
my $err4 = slurp("$tmp/stderr.4");
check($st4 eq '0', 'no-DATE run exits 0', "status $st4\nstderr: $err4");
check(
    index($err4, 'does not support DATE') >= 0,
    'no-DATE run warns that the checkpoint uses local time', $err4,
);
my $mtime4 = (stat $checkpoint4)[9];
check(
    defined($mtime4) && $mtime4 >= $start4 && $mtime4 <= $received,
    'no-DATE run checkpoints the time read before NEWNEWS, not the write time',
    "mtime "
      . (defined($mtime4) ? $mtime4 : 'undef')
      . ", start $start4, NEWNEWS received $received",
);

# Run 5: the server's DATE reply carries a timestamp longer than 14 digits.
# nntpget must reject it rather than keep the first 14 digits, so the run fails
# and the checkpoint is left untouched.
my $checkpoint5 = "$tmp/checkpoint5";
append($checkpoint5, "start\n");
utime($m0, $m0, $checkpoint5) or die "cannot set checkpoint time: $!\n";
my ($st5, undef) = run_nntpget($checkpoint5, 5);
my $err5 = slurp("$tmp/stderr.5");
check($st5 eq '1', 'over-long DATE run exits 1', "status $st5\nstderr: $err5");
check(
    index($err5, 'malformed DATE') >= 0,
    'over-long DATE run reports a malformed DATE response', $err5,
);
my $mtime5 = (stat $checkpoint5)[9];
check(
    defined($mtime5) && $mtime5 == $m0,
    'over-long DATE run leaves the checkpoint unchanged',
    "mtime " . (defined($mtime5) ? $mtime5 : 'undef') . ", want $m0",
);

# Run 6: the DATE reply is a valid 14-digit timestamp followed by text.
# nntpget must use the timestamp and ignore the trailing text, so the run
# succeeds and the checkpoint advances to that server time.
my $checkpoint6 = "$tmp/checkpoint6";
append($checkpoint6, "start\n");
utime($m0, $m0, $checkpoint6) or die "cannot set checkpoint time: $!\n";
my ($st6, undef) = run_nntpget($checkpoint6, 6);
my $err6 = slurp("$tmp/stderr.6");
check($st6 eq '0', 'trailing-text run exits 0', "status $st6\nstderr: $err6");
my $mtime6 = (stat $checkpoint6)[9];
check(
    defined($mtime6) && $mtime6 == $t1,
    'trailing-text DATE run checkpoints the parsed server time',
    "mtime " . (defined($mtime6) ? $mtime6 : 'undef') . ", want $t1",
);

# A peer can close the connection without sending a DATE reply.
my ($eof_status) = run_nntpget($checkpoint, 'eof');
my $eof_err = slurp("$tmp/stderr.eof");
check(
    $eof_status eq '1'
      && $eof_err =~ /cannot query the date from 127\.0\.0\.1$/m
      && (stat $checkpoint)[9] == $t1,
    'EOF at DATE reports the failed command without a stale system error',
    "status $eof_status\n$eof_err",
);

# The temporary file needs its own name even if the checkpoint already
# uses all the space available for a directory entry.
my $limit = POSIX::pathconf($tmp, POSIX::_PC_NAME_MAX());
if (defined($limit) && $limit > 0 && $limit <= 1024) {
    my $long = "$tmp/" . ('x' x $limit);
    append($long, "start\n");
    utime($m0, $m0, $long) or die "cannot set checkpoint time: $!\n";
    my ($status) = run_nntpget($long, 'long');
    check(
        $status eq '0' && (stat $long)[9] == $t1,
        'a checkpoint name of NAME_MAX bytes can be updated',
        "status $status\n" . slurp("$tmp/stderr.long"),
    );
} else {
    $n++;
    print "ok $n # skip no usable file name limit\n";
}

# NNTPlocalopen uses a different transport without Unix domain sockets.
if (slurp("$build/../include/config.h")
    !~ /^#define HAVE_UNIX_DOMAIN_SOCKETS 1/m)
{
    while ($n < $plan) {
        $n++;
        print "ok $n # skip no Unix domain sockets\n";
    }
    exit 0;
}
require IO::Socket::UNIX;

# Use an empty hisv6 database so both articles are offered to the local peer.
append("$tmp/history", '');
system("$build/../expire/makedbz", '-o', '-s', '10') == 0
  or die "cannot create the history indexes\n";
$local = IO::Socket::UNIX->new(
    Local  => "$tmp/nntpin",
    Listen => 5,
) or die "cannot listen on $tmp/nntpin: $!\n";

for my $tag (qw(initial unanswered final noack fetch abort settled)) {
    my $offers = "$tmp/offers.$tag";
    append($offers, "start\n");
    utime($m0, $m0, $offers) or die "cannot set checkpoint time: $!\n";
    my ($status, $out) = run_nntpget($offers, $tag, '-o');
    my $commands = slurp("$tmp/local.$tag");
    my $err = slurp("$tmp/stderr.$tag");
    my $diag = "status $status\n$commands$out$err";
    my $exchange = "IHAVE $ids[0]\n";

    if ($tag eq 'settled') {
        check(
            $status eq '0'
              && $commands eq $exchange . ".\nIHAVE $ids[1]\nQUIT\n"
              && $out eq ''
              && (stat $offers)[9] == $t1,
            'a settled offer after 430 lets the next offer proceed',
            $diag,
        );
        next;
    } elsif ($tag eq 'abort') {
        check(
            $commands eq $exchange . ".\nQUIT\n" && $err =~ /436/,
            'nntpget sends QUIT after a 436 reply to the empty article',
            $diag,
        );
    } elsif ($tag eq 'initial') {
        check(
            $commands eq $exchange . "QUIT\n" && $err =~ /436/,
            'initial IHAVE deferral stops further offers', $diag,
        );
    } elsif ($tag eq 'unanswered') {
        check(
            $commands eq $exchange && $err =~ /cannot offer \Q$ids[0]\E/,
            'EOF before the IHAVE reply closes the connection without QUIT',
            $diag,
        );
    } elsif ($tag eq 'noack') {
        check(
            $commands =~ /\n\.\n\z/ && $err =~ /no reply after \Q$ids[0]\E/,
            'EOF after the article closes the connection without QUIT',
            $diag,
        );
    } elsif ($tag eq 'final') {
        check(
            index($commands, "Body of $ids[0].\n.\nQUIT\n") >= 0
              && $err =~ /403/,
            'final IHAVE failure stops further offers', $diag,
        );
    } else {
        check(
            $commands eq $exchange && $err =~ /403/,
            'failed ARTICLE closes an unfinished offer without QUIT', $diag,
        );
    }
    check(
        $status eq '1'
          && $out eq "$ids[0]\n$ids[1]\n"
          && (stat $offers)[9] == $m0
          && slurp($offers) eq "start\n",
        "$tag failure returns both retry IDs and keeps the checkpoint", $diag,
    );
}

# A failed retry write must end the run before another blocking stdin read.
my ($pipe_status) = run_nntpget(undef, 'pipe', '-o');
my $pipe_err = slurp("$tmp/stderr.pipe");
check(
    $pipe_status eq '1'
      && $pipe_err =~ /436/
      && $pipe_err =~ /cannot write to stdout/,
    'a broken retry pipe stops nntpget without waiting for stdin EOF',
    "status $pipe_status\n$pipe_err",
);

my ($verbose_status) = run_nntpget(undef, 'verbose', '-o', '-v');
my $verbose_err = slurp("$tmp/stderr.verbose");
check(
    $verbose_status eq '1'
      && $verbose_err =~ /cannot write to stdout/
      && slurp("$tmp/local.verbose") eq "IHAVE $ids[0]\n",
    'a broken verbose output pipe closes the unfinished offer',
    "status $verbose_status\n$verbose_err",
);
my $remote = slurp("$tmp/remote.verbose");
check(
    $verbose_status eq '1' && $remote eq "EOF\n",
    'a broken verbose output pipe closes the source without waiting for data',
    "status $verbose_status\n$remote$verbose_err",
);

# A failed connection to the local server happens before any offer, so it
# must name the local server, write no retry IDs and keep the checkpoint.
close($local);
unlink("$tmp/nntpin") or die "cannot remove $tmp/nntpin: $!\n";
my $nolocal = "$tmp/offers.nolocal";
append($nolocal, "start\n");
utime($m0, $m0, $nolocal) or die "cannot set checkpoint time: $!\n";
my ($nolocal_status, $nolocal_out) = run_nntpget($nolocal, 'nolocal', '-o');
my $nolocal_err = slurp("$tmp/stderr.nolocal");
check(
    $nolocal_status eq '1'
      && $nolocal_out eq ''
      && $nolocal_err =~ /cannot connect to local server/
      && (stat $nolocal)[9] == $m0
      && slurp($nolocal) eq "start\n",
    'a failed local connection writes no retry IDs and keeps the checkpoint',
    "status $nolocal_status\n$nolocal_out$nolocal_err",
);
