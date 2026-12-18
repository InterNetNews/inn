#! /usr/bin/env perl
# Check max_rate where nnrpd can read it, including in groups and includes.

use strict;
use warnings;

use File::Temp qw(tempdir);
use FindBin qw($Bin);
use POSIX qw(LONG_MAX);

my $script = "$Bin/../../scripts/inncheck.in";
my $etc = tempdir(CLEANUP => 1);
my $number = 0;
$| = 1;

sub write_file {
    my ($file, $text) = @_;
    open(my $out, '>', "$etc/$file") or die "cannot create $file: $!";
    print {$out} $text;
    close($out) or die "cannot close $file: $!";
}

sub check {
    my ($name, $config, ($error)) = @_;
    write_file('readers.conf', $config);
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
        @ARGV = ('--noperm', 'readers.conf');
        alarm 10;
        do $script;
        die "cannot run $script: $@ $!";
    }
    my $output = join('', <$out>);
    close($out);
    my $status = $?;
    my $ok
      = defined($error)
      ? ($status == 256 && $output =~ $error)
      : ($status == 0 && $output eq '');
    $number++;
    print($ok ? 'ok' : 'not ok', " $number - $name\n");
    if (!$ok) {
        print "# wait status $status\n";
        print "# $_\n" for split(/\n/, $output);
    }
}

print "1..16\n";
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
