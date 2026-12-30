#!/usr/bin/env perl
#
# Posting errors must be reported and preserve an article for recovery.

use strict;
use warnings;
use File::Spec;
use File::Temp qw(tempdir);
use IO::Socket::INET;
use POSIX qw(_exit);

my $build = $ENV{C_TAP_BUILD} || (-d 'tests/clients' ? 'tests' : '.');
my $inews = File::Spec->rel2abs("$build/clients/inews-test");
my $work = tempdir(CLEANUP => 1);
mkdir "$work/home" or die "mkdir home: $!";
$ENV{INEWS_TEST_HOME} = "$work/home";
delete $ENV{INEWS_TEST_SIGNATURE};
my $listener = IO::Socket::INET->new(
    LocalAddr => '127.0.0.1', Listen => 1, Proto => 'tcp',
) or die "listen: $!";
$ENV{INNCONF} = "$work/inn.conf";
$ENV{NNTPSERVER} = '127.0.0.1';

sub write_file {
    my ($name, $data) = @_;
    open(my $out, '>', "$work/$name") or die "open $name: $!";
    print {$out} $data or die "write $name: $!";
    close($out) or die "close $name: $!";
}

sub read_file {
    my ($name) = @_;
    return '' unless -f "$work/$name";
    open(my $in, '<', "$work/$name") or die "open $name: $!";
    my $data = do { local $/; <$in> };
    close($in) or die "close $name: $!";
    return $data;
}

sub clear_copy {
    if (-d "$work/home/dead.article") {
        rmdir "$work/home/dead.article" or die "rmdir dead.article: $!";
    } elsif (-e "$work/home/dead.article") {
        unlink "$work/home/dead.article" or die "unlink dead.article: $!";
    }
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

sub run_inews {
    my ($mode, $article, $from_file) = @_;
    write_file('article', $article);
    my $port = $listener->sockport;
    my $pid = fork();
    defined $pid or die "fork: $!";
    if ($pid == 0) {
        close $listener;
        $SIG{PIPE} = 'DEFAULT';
        open(STDOUT, '>', "$work/output") or die "open output: $!";
        open(STDERR, '>', "$work/errors") or die "open errors: $!";
        my @args = ('-h', '-P', '-p', $port);
        push @args, '-S' if $mode ne 'signature' && $mode ne 'dump';
        push @args, '-D' if $mode eq 'dump';
        if ($from_file) {
            push @args, "$work/article";
        } else {
            open(STDIN, '<', "$work/article") or die "open article: $!";
        }
        alarm 15;
        exec($inews, @args) or _exit(127);
    }
    my ($status, $id) = (-1, '');
    eval {
        local $SIG{ALRM} = sub { die "timed out waiting for inews\n" };
        alarm 15;
        my $server = $listener->accept or die "accept: $!";
        $server->autoflush(1);
        if ($mode eq 'connect' || $mode eq 'dump') {
            # A bound, non-listening socket does not refuse promptly on
            # every platform.  Refuse the NNTP session with a 400 instead.
            print {$server} "400 server unavailable\r\n";
        } else {
            print {$server} "200 test server ready\r\n";
            command($server, 'mode reader');
            print {$server} "200 posting allowed\r\n";
            if ($mode ne 'bad' && $mode ne 'signature') {
                command($server, 'post');
                if ($mode eq 'reject') {
                    print {$server} "440 posting rejected\r\n";
                } else {
                    print {$server} "340 send article\r\n";
                    my $line;
                    while (defined($line = <$server>)) {
                        $id = $1 if $line =~ /^Message-ID: (.+)\r\n$/;
                        last
                          if $mode eq 'drop'
                          ? $line eq "\r\n"
                          : $line eq ".\r\n";
                    }
                    defined $line or die "article ended at EOF\n";
                    print {$server} "240 article received\r\n"
                      if $mode ne 'drop' && $mode ne 'ambiguous';
                }
            }
            if ($mode ne 'drop'
                && $mode ne 'quit'
                && $mode ne 'ambiguous')
            {
                command($server, 'quit');
                print {$server} $mode eq 'quit-bad'
                  ? "500 QUIT not understood\r\n"
                  : "205 closing connection\r\n";
            }
        }
        close $server or die "close server: $!";
        waitpid($pid, 0) == $pid or die "waitpid: $!";
        $status = $?;
        alarm 0;
    };
    my $error = $@;
    if ($error) {
        alarm 0;
        kill 'KILL', $pid;
        waitpid($pid, 0);
        die "$mode: $error";
    }
    return ($status, read_file('errors'), read_file('output'), $id);
}

sub body {
    my ($article) = @_;
    $article =~ s/\A.*?\n\n//s;
    return $article;
}

print "1..63\n";
my $headers = "From: Reader <reader\@example.invalid>\n"
  . "Newsgroups: example.test\nSubject: test\n\n";
my $body = "Recovery body.\n";
my ($status, $error, $output, $id) = run_inews('ok', $headers . $body);
check($status == 0, 'successful post exits with 0');
check($error eq '', 'successful post has no diagnostic');
check(!-e "$work/home/dead.article", 'successful post saves no copy');

my $large = (('x' x 990) . "\n") x 4300;
($status, $error, $output, $id) = run_inews('drop', $headers . $large);
my $saved = read_file('home/dead.article');
check($status == (1 << 8), 'broken posting connection exits with 1');
check(
    scalar($error =~ /cannot send article to server:/),
    'broken posting connection reports the write error',
);
check(body($saved) eq $large, 'broken connection preserves the complete body');
check(
    $id ne '' && index($saved, "Message-ID: $id\n") >= 0,
    'recovery copy retains the offered Message-ID',
);
my $notices = () = $error =~ /article saved in /g;
check($notices == 1, 'QUIT failure does not save a second copy');

clear_copy();
my $previous = "Previously saved article\n";
write_file('home/dead.article', $previous);
($status, $error) = run_inews('connect', $headers . $body);
$saved = read_file('home/dead.article');
check($status == (1 << 8), 'connection failure exits with 1');
check(
    substr($saved, 0, length($previous)) eq $previous,
    'appending retains an earlier recovery copy',
);
check(
    body(substr($saved, length($previous))) eq $body,
    'connection failure saves the complete article',
);
check(
    index($error, "$work/home/dead.article") >= 0,
    'connection failure names the recovery file',
);
check(
    index($error, 'spooled') < 0,
    'connection failure does not claim queuing',
);

clear_copy();
($status, $error) = run_inews('reject', $headers . $body);
$saved = read_file('home/dead.article');
check($status == (1 << 8), 'server rejection exits with 1');
check(body($saved) eq $body, 'server rejection saves the article body');
check(
    scalar($saved =~ /^Message-ID: <[^>]+>$/m),
    'rejected article has its prepared headers',
);

clear_copy();
my $invalid = "From: Reader <reader\@example.invalid>\n\n$body";
($status, $error) = run_inews('bad', $invalid);
check($status == (1 << 8), 'header validation failure exits with 1');
check(
    read_file('home/dead.article') eq $invalid,
    'header validation failure preserves the original input',
);

# A link to itself cannot be opened, even by root.
clear_copy();
symlink('.signature', "$work/home/.signature") or die "symlink: $!";
($status, $error) = run_inews('signature', $headers . $body);
unlink "$work/home/.signature" or die "unlink .signature: $!";
check($status == (1 << 8), 'unusable signature file exits with 1');
check(
    scalar($error =~ /cannot open signature file/),
    'unusable signature file is reported',
);
check(
    read_file('home/dead.article') eq $headers . $body,
    'unusable signature file preserves the original input',
);

# A failed read can return some signature text or none at all.
for my $part ('', 'partial') {
    my $when = length($part) ? 'after some data' : 'before any data';
    local $ENV{INEWS_TEST_SIGNATURE} = $part;
    clear_copy();
    ($status, $error) = run_inews('signature', $headers . $body);
    check($status == (1 << 8), "signature read error $when exits with 1");
    check(
        scalar($error =~ /cannot read signature file/),
        "signature read error $when is reported",
    );
    check(
        read_file('home/dead.article') eq $headers . $body,
        "signature read error $when preserves the original input",
    );
}

clear_copy();
mkdir "$work/home/dead.article" or die "mkdir dead.article: $!";
($status, $error) = run_inews('reject', $headers . $body);
check($status == (1 << 8), 'failure to save still exits with 1');
check(
    index($error, "cannot save article in $work/home/dead.article") >= 0,
    'failure to save names the recovery file',
);
my $failures = () = $error =~ /cannot save article in /g;
check($failures == 1, 'failure to save does not recurse');

clear_copy();
($status, $error, $output, $id) = run_inews('ambiguous', $headers . $body);
$saved = read_file('home/dead.article');
check($status == (1 << 8), 'unconfirmed delivery exits with 1');
check(body($saved) eq $body, 'unconfirmed delivery saves the complete body');
check(
    $id ne '' && index($saved, "Message-ID: $id\n") >= 0,
    'unconfirmed delivery preserves the offered Message-ID',
);
check(
    scalar($error =~ /no reply from server after sending the article/),
    'unconfirmed delivery reports the missing reply',
);
$notices = () = $error =~ /article saved in /g;
check($notices == 1, 'unconfirmed delivery saves only one copy');

for my $mode ('quit', 'quit-bad') {
    clear_copy();
    ($status, $error) = run_inews($mode, $headers . $body);
    check($status == 0, "$mode after acceptance exits with 0");
    check(
        !-e "$work/home/dead.article",
        "$mode after acceptance saves no copy",
    );
    check(
        scalar($error =~ /(?:cannot send quit|server did not reply to quit)/),
        "$mode after acceptance warns about the close",
    );
    check(
        index($error, 'article not posted') < 0,
        "$mode after acceptance does not report a failed post",
    );
}

clear_copy();
($status, $error, $output) = run_inews('dump', $headers . $body);
check($status == 0, 'offline dump still exits with 0');
check(!-e "$work/home/dead.article", 'offline dump saves no recovery copy');
check(body($output) eq $body, 'a missing signature leaves the body intact');

write_file('home/.signature', "Reader\n");
($status, $error, $output) = run_inews('dump', $headers . $body);
unlink "$work/home/.signature" or die "unlink .signature: $!";
check(
    $status == 0 && body($output) eq $body . "-- \nReader\n",
    'a readable signature is appended to the article',
);

# Every empty header must be skipped before parsing the following field.
($status, $error, $output) = run_inews(
    'dump', "X-Empty-One:\nX-Empty-Two:\n" . $headers . $body,
);
check($status == 0, 'consecutive empty headers are accepted');
check($output !~ /^X-Empty-/m, 'all consecutive empty headers are removed');
check(body($output) eq $body, 'skipping empty headers preserves the body');

($status, $error, $output) = run_inews(
    'dump', "X-Empty:\nX-Bad:value\n" . $headers . $body,
);
check(
    $status == (1 << 8),
    'a malformed header after an empty one is rejected',
);
check(
    scalar($error =~ /no space after colon in "X-Bad:value\.\.\."/),
    'the header following an empty one is validated',
);

# A colon in a later line does not complete the current header field.
($status, $error, $output) = run_inews(
    'dump', "X-No-Colon\nX-Other: value\n" . $headers . $body,
);
check($status == (1 << 8), 'a colon only in a later header is rejected');
check(
    scalar($error =~ /no colon in header field "X-No-Colon\.\.\."/),
    'the diagnostic omits the next header',
);

($status, $error) = run_inews('dump', "X-No-Colon\n\n$body");
check($status == (1 << 8), 'a missing colon in the last field is rejected');
check(
    scalar($error =~ /no colon in header field "X-No-Colon\.\.\."/),
    'the diagnostic omits the article body',
);

# Reading from standard input would add the missing final newline.
($status, $error) = run_inews('dump', 'Subject: t', 1);
check($status == (1 << 8), 'an unterminated header-only file is rejected');
check(
    scalar($error =~ /article is all headers/),
    'a missing final newline does not hide the colon',
);

# Use a named file so the buffer fits the article.  Keep the short field
# last and the body small so ASan can catch a read past the buffer.
my $short = $headers;
chomp $short;
$short .= "P: x\n\nBody.\n";
($status, $error, $output) = run_inews('dump', $short, 1);
check($status == 0, 'a short unknown header name is accepted');
check(scalar($output =~ /^P: x$/m), 'the short header is preserved');
check(body($output) eq "Body.\n",
    'the body after a short header is preserved');

# The name and colon must refer to the same field after skipping an empty one.
($status, $error, $output)
  = run_inews('dump', "X-Empty:\n" . $headers . $body);
check($status == 0, 'a known header after an empty one is accepted');
my @from = $output =~ /^(From:.*)$/mg;
check(
    @from == 1 && $from[0] eq 'From: Reader <reader@example.invalid>',
    'the known header after an empty one is recognized exactly once',
);

close $listener or die "close listener: $!";
