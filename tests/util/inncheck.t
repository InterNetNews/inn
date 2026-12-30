#! /usr/bin/env perl
# Check max_rate where nnrpd can read it, including in groups and includes,
# and the shell script printed by --fix.

use strict;
use warnings;

use File::Temp qw(tempdir);
use FindBin qw($Bin);
use POSIX qw(LONG_MAX);

my $script = "$Bin/../../scripts/inncheck.in";
my $etc = tempdir(CLEANUP => 1);
my $user = "news service's user";
my $group = "news editors' group";
my $number = 0;
$| = 1;

sub write_file {
    my ($file, $text) = @_;
    open(my $out, '>', "$etc/$file") or die "cannot create $file: $!";
    print {$out} $text;
    close($out) or die "cannot close $file: $!";
}

# Run inncheck and return its wait status and output.
sub run {
    my (@args) = @_;
    my $pid = open(my $out, '-|');
    defined $pid or die "cannot fork: $!";
    if ($pid == 0) {
        # Supply the paths used at startup without an installed INN::Config.
        for my $var (
            qw(
                active patharchive badnews pathoutgoing ctlfile
                pathcontrol expirectl history pathetc inews pathbin
                innd pathrun pathlog newsfeeds newslib rnews
                pathtmp pathincoming patharticles
            )
        ) {
            no strict 'refs';
            ${"INN::Config::$var"} = $etc;
        }
        # No file has this owner and group.
        my %other = (
            runasuser  => $user,
            runasgroup => $group,
            inewsmode  => 0555,
            rnewsmode  => 0555,
            filemode   => 0664,
        );
        for my $var (keys %other) {
            no strict 'refs';
            ${"INN::Config::$var"} = $other{$var};
        }
        @ARGV = @args;
        alarm 10;
        do $script;
        die "cannot run $script: $@ $!";
    }
    my $output = join('', <$out>);
    close($out);
    return ($?, $output);
}

sub report {
    my ($name, $ok, $status, $output) = @_;
    $number++;
    print($ok ? 'ok' : 'not ok', " $number - $name\n");
    if (!$ok) {
        print "# wait status $status\n";
        print "# $_\n" for split(/\n/, $output);
    }
}

sub check {
    my ($name, $config, ($error)) = @_;
    write_file('readers.conf', $config);
    my ($status, $output) = run('--noperm', 'readers.conf');
    my $ok
      = defined($error)
      ? ($status == 256 && $output =~ $error)
      : ($status == 0 && $output eq '');
    report($name, $ok, $status, $output);
}

print "1..25\n";
my $max = LONG_MAX;
check('zero disables the limit', "access a { max_rate: 0 }\n");
check('signed decimal', "access a { max_rate: +1024 }\n");
check('signed zero', "access a { max_rate: -0 }\n");
check('largest rate', "access a { max_rate: $max }\n");
check(
    'overflow', "access a { max_rate: ${max}0 }\n",
    qr/readers\.conf:1: .*max_rate/,
);
check('negative rate', "access a { max_rate: -1 }\n", qr/readers\.conf:1: /);
check('unit suffix', "access a { max_rate: 10k }\n", qr/readers\.conf:1: /);
check('group defaults', <<'END');
group limits {
    max_rate: 1024
    group nested {
        access local { users: reader read: "*" }
    }
}
END
check(
    'invalid group rate', "group limits { max_rate: 10k }\n",
    qr/readers\.conf:1: .*max_rate/,
);
check('global default', "max_rate: 1024\naccess a { users: reader }\n");
mkdir "$etc/sub" or die "cannot create subdirectory: $!";
write_file('sub/extra', "include rates\n");
write_file('rates', "access remote {\n    max_rate: 10k\n}\n");
check('nested include', "include $etc/sub/extra\n", qr/rates:2: .*max_rate/);
write_file('rates', "access remote { max_rate: 512 }\n");
check(
    'return to the including file',
    "include rates access a { max_rate: -1 }\n",
    qr/readers\.conf:1: /,
);
check('missing include', "include missing\n", qr/readers\.conf:1: .*missing/);
check(
    'repeat a finished include',
    "group one { include rates }\ngroup two { include rates }\n",
);
check(
    'include inside access', "access a { include rates }\n",
    qr/readers\.conf:1: .*include/,
);
write_file('rates', "include ./sub/extra\n");
check('recursive include', "include sub/extra\n", qr/rates:1: .*recursive/);

# The last character can be part of an action or a required separator.
for my $case (
    ['control.ctl', 'all:*:*:drop', 'control action'],
    ['newsfeeds', 'ME:*::', 'newsfeeds entry'],
    ['newsfeeds', "ME:\\\n  *::", 'continued newsfeeds entry'],
) {
    my ($file, $text, $name) = @$case;
    write_file($file, $text);
    my ($status, $output) = run('--noperm', "$file=$etc/$file");
    report(
        "$name without a final newline", $status == 0 && $output eq '',
        $status, $output,
    );
}

# With --fix, everything but the commands must be a comment.
write_file('newsfeeds', "ME:*::\nnews.example.com:*:Tq:\nbad line\n");
my ($status, $output)
  = run('--fix', '--perm', '--verbose', "newsfeeds=$etc/newsfeeds");
my $ok = $output =~ /^chown /m;
$ok &&= $output =~ /^\# .*newsfeeds:2: bad value `q'/m;
$ok &&= $output =~ /^\# .*newsfeeds:3: malformed line/m;
$ok &&= $output =~ /^\# Looking at .*newsfeeds/m;
$ok &&= $output =~ /^\# ME, news\.example\.com, done\.$/m;
$ok &&= !grep({ !/^(?:\# |ch(?:own|grp|mod) )/ } split(/\n/, $output));
report('valid shell script', $ok, $status, $output);

# A usage error must not reach the shell either.
($status, $output) = run('--fix', '--perm', 'no-such-file');
report(
    'usage error not in script', $status == 256 && $output eq '',
    $status, $output,
);

# Force a mode mismatch to get a chmod command as well.  Have the shell
# print one argument per line in place of running the three commands.
my $path = "$etc/it's a %s feed file";
rename("$etc/newsfeeds", $path) or die "cannot rename newsfeeds: $!";
chmod 0755, $path or die "cannot change mode of $path: $!";
($status, $output) = run('--fix', '--perm', "newsfeeds=$path");
my %expected = (chown => $user, chgrp => $group, chmod => '664');
for my $command (qw(chown chgrp chmod)) {
    my ($args) = $output =~ /^$command (.*feed file.*)$/m;
    $ok = defined($args)
      && qx(printf '%s\\n' $args) eq "$expected{$command}\n$path\n";
    report("quoted $command arguments", $ok, $status, $output);
}

my $message = "# $path:0: mode 755, should be between 400 and 664\n";
report(
    'literal percent in mode diagnostic', index($output, $message) >= 0,
    $status, $output,
);
