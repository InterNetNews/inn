#! /usr/bin/env perl
#
# Test that newgroup and checkgroups reject description line breaks created
# by charset conversion before changing active or newsgroups or sending mail.

use strict;
use warnings;

use Encode;
use File::Temp qw(tempdir);

$| = 1;

package FakeHead;

sub new {
    my ($class, $control, $charset) = @_;
    return bless({ control => $control, charset => $charset }, $class);
}

sub stringify {
    return "From: admin\@example.invalid\nControl: " . $_[0]{control} . "\n";
}

sub mime_attr {
    return $_[0]{charset} if $_[1] eq 'Content-Type.charset';
    return;
}
sub mime_type { return 'text/plain' }

package FakeArticle;

sub new {
    my ($class, $control, $body, $charset) = @_;
    return bless(
        { head => FakeHead->new($control, $charset), body => $body },
        $class,
    );
}
sub head { return $_[0]{head} }
sub stringify_body { return $_[0]{body} }
sub parts { return wantarray ? () : 0 }

package main;

my $top;
my $source = $ENV{C_TAP_SOURCE} || '.';
for my $dir ("$source/..", '..', '../..', '.') {
    if (-r "$dir/control/modules/newgroup.pl") {
        $top = $dir;
        last;
    }
}
die "cannot find control/modules/newgroup.pl\n" unless $top;

# These are fixed, local fixtures.  Fail if the runtime cannot reproduce the
# conversion that the regression checks; do not silently skip the core cases.
die "UTF-7 is unavailable\n" unless Encode::find_encoding('UTF-7');
for my $case (['+AAo-', "\n"], ['+AA0-', "\r"]) {
    my $decoded = 'Before' . $case->[0] . 'After';
    my $expected = 'Before' . $case->[1] . 'After';
    Encode::from_to($decoded, 'UTF-7', 'utf-8');
    die "UTF-7 fixture did not decode the expected line break\n"
      unless $decoded eq $expected;
}

my $tmp = tempdir(CLEANUP => 1);
mkdir("$tmp/locks") or die "cannot create $tmp/locks: $!\n";

sub spew {
    my ($file, $content) = @_;
    open(my $fh, '>', $file) or die "cannot write $file: $!\n";
    print $fh $content;
    close($fh) or die "cannot close $file: $!\n";
    return;
}

sub slurp {
    my ($file) = @_;
    open(my $fh, '<', $file) or die "cannot read $file: $!\n";
    local $/;
    my $content = <$fh>;
    close($fh) or die "cannot close $file: $!\n";
    return $content;
}

{
    no warnings 'once';
    $INN::Config::active = "$tmp/active";
    $INN::Config::newsgroups = "$tmp/newsgroups";
    $INN::Config::locks = "$tmp/locks";
    $INN::Config::newsbin = "$tmp/bin";
    $INN::Config::pathbin = "$tmp/bin";
    $INN::Config::newsuser = 'news';
    $INN::Config::pathdb = $tmp;
}

my (@commands, @mail, @logs, @locks, @lists);
sub logdie { die "logdie: $_[0]\n" }
sub logmsg { push @logs, $_[0]; return }
sub logger { die "unexpected logger call\n" }

sub local_docheckgroups {
    my ($body) = @_;
    push @lists, join("\n", @$body);
    return;
}

sub sendmail {
    push @mail, $_[0];
    my $message = '';
    open(my $fh, '>', \$message) or die "cannot open mail buffer: $!\n";
    return $fh;
}

sub ctlinnd {
    push @commands, [@_];
    my (undef, $group, $flag) = @_;
    open(my $fh, '>>', $INN::Config::active)
      or die "cannot append active: $!\n";
    print $fh "$group 0000000010 0000000001 $flag\n";
    close($fh) or die "cannot close active: $!\n";
    return 1;
}

{
    no warnings 'once';
    *INN::Utils::Shlock::lock = sub { push @locks, 'lock'; return 1 };
    *INN::Utils::Shlock::unlock = sub { push @locks, 'unlock'; return 1 };
}

## no critic (RequireBarewordIncludes)
require "$top/control/modules/newgroup.pl";
require "$top/control/modules/checkgroups.pl";
## use critic

my $sender = 'admin@example.invalid';
my $base_active = "alt.keep 0000000010 0000000001 y\n"
  . "alt.existing 0000000010 0000000001 y\n";
my $base_newsgroups
  = "alt.keep\tKept description.\n" . "alt.existing\tOld description.\n";

sub reset_state {
    spew($INN::Config::active, $base_active);
    spew($INN::Config::newsgroups, $base_newsgroups);
    @commands = ();
    @mail = ();
    @logs = ();
    @locks = ();
    @lists = ();
    return;
}

sub run_newgroup {
    my ($group, $description, $charset, $action, $moderated) = @_;
    my $body = "For your newsgroups file:\n$group\t$description\n";
    my $article = FakeArticle->new("newgroup $group", $body, $charset);
    my $ok = eval {
        control_newgroup(
            [$group, ($moderated ? 'moderated' : '')], $sender, $sender,
            '', $action, undef, 1, $article, [], 'utf-8',
        );
        1;
    };
    return $ok ? '' : $@;
}

sub run_checkgroups {
    my ($body, $action, $drop) = @_;
    my $article = FakeArticle->new('checkgroups', $body, 'UTF-7');
    control_checkgroups(
        ['^alt[.]'], $sender, $sender, '', $action, undef, 1, $article,
        [], 'utf-8', '', $drop, [],
    );
    return;
}

my ($n, $failures) = (0, 0);

sub check {
    my ($ok, $name, ($diagnostic)) = @_;
    $n++;
    $failures++ unless $ok;
    print(($ok ? 'ok' : 'not ok') . " $n - $name\n");
    if (!$ok && defined $diagnostic) {
        print "# $_\n" for split(/\n/, $diagnostic);
    }
    return;
}

print "1..59\n";

my @encoded = (
    ['LF', "Ordinary+AAo-alt.keep\tInjected description."],
    ['CR', "Ordinary+AA0-alt.keep\tInjected description."],
);

for my $target ('alt.created', 'alt.existing') {
    for my $case (@encoded) {
        my ($break, $description) = @$case;
        reset_state();
        my $error = run_newgroup($target, $description, 'UTF-7', 'doit', 0);
        my $label = "$target decoded $break";
        check($error eq '', "$label returns normally", $error);
        check(
            @logs == 1 && scalar($logs[0] =~ /Line break in description/),
            "$label is rejected", join("\n", @logs),
        );
        check(
            slurp($INN::Config::active) eq $base_active,
            "$label leaves active unchanged",
        );
        check(
            slurp($INN::Config::newsgroups) eq $base_newsgroups,
            "$label leaves all descriptions unchanged",
            slurp($INN::Config::newsgroups),
        );
        check(
            !@commands && !@mail && !@locks,
            "$label has no command, mail, or lock side effect",
        );
    }
}

# Continue after the final rejected article without resetting the files.
my $error = run_newgroup(
    'alt.next', 'Next valid description.', 'utf-8',
    'doit', 0,
);
check($error eq '', 'the next valid newgroup returns normally', $error);
check(
    @commands == 1
      && $commands[0][1] eq 'alt.next'
      && $commands[0][2] eq 'y',
    'the next valid newgroup reaches ctlinnd',
);
check(
    slurp($INN::Config::active) eq $base_active
      . "alt.next 0000000010 0000000001 y\n",
    'the next valid newgroup changes only its active entry',
);
check(
    slurp($INN::Config::newsgroups) eq $base_newsgroups
      . "alt.next\t\tNext valid description.\n",
    'the next valid newgroup preserves unrelated descriptions',
);

for my $case (@encoded) {
    my ($break, $description) = @$case;
    reset_state();
    $error = run_newgroup('alt.created', $description, 'UTF-7', 'mail', 0);
    check($error eq '', "decoded $break mail action returns normally", $error);
    check(
        @logs == 1 && scalar($logs[0] =~ /Line break in description/),
        "decoded $break mail action is rejected", join("\n", @logs),
    );
    check(
        slurp($INN::Config::active) eq $base_active,
        "decoded $break mail action leaves active unchanged",
    );
    check(
        slurp($INN::Config::newsgroups) eq $base_newsgroups,
        "decoded $break mail action leaves descriptions unchanged",
    );
    check(
        !@commands && !@mail && !@locks,
        "decoded $break mail action sends no mail",
    );
}

reset_state();
$error = run_newgroup(
    'alt.created', 'Ordinary description.', 'utf-8',
    'doit', 0,
);
check($error eq '', 'an ordinary description returns normally', $error);
check(
    @commands == 1
      && $commands[0][1] eq 'alt.created'
      && $commands[0][2] eq 'y',
    'an ordinary newgroup reaches ctlinnd',
);
check(
    slurp($INN::Config::active) eq $base_active
      . "alt.created 0000000010 0000000001 y\n",
    'an ordinary newgroup adds the active entry',
);
check(
    slurp($INN::Config::newsgroups) eq $base_newsgroups
      . "alt.created\t\tOrdinary description.\n",
    'an ordinary description is written without altering other records',
);

reset_state();
my $utf8_description = "Caf\xC3\xA9 reports.";
$error = run_newgroup('alt.existing', $utf8_description, 'utf-8', 'doit', 0);
check($error eq '', 'a UTF-8 update returns normally', $error);
check(!@commands && !@mail, 'a description-only update needs no command');
check(
    slurp($INN::Config::active) eq $base_active,
    'a description-only update leaves active unchanged',
);
check(
    slurp($INN::Config::newsgroups) eq "alt.keep\tKept description.\n"
      . "alt.existing\t\t$utf8_description\n",
    'a UTF-8 update preserves the unrelated description',
);

reset_state();
$error = run_newgroup(
    'alt.moderated', 'Moderated reports (Moderated)',
    'utf-8', 'doit', 1,
);
check($error eq '', 'a moderated description returns normally', $error);
check(
    @commands == 1
      && $commands[0][1] eq 'alt.moderated'
      && $commands[0][2] eq 'm',
    'a moderated newgroup reaches ctlinnd with the moderated flag',
);
check(
    slurp($INN::Config::active) eq $base_active
      . "alt.moderated 0000000010 0000000001 m\n",
    'a moderated newgroup adds the active entry',
);
check(
    slurp($INN::Config::newsgroups) eq $base_newsgroups
      . "alt.moderated\t\tModerated reports (Moderated)\n",
    'a moderated description preserves unrelated records',
);

# Local description rules still have to respect the file format.
{
    no warnings 'once';
    my @checked;
    local *local_checkdescription = sub { push @checked, $_[0]; return '' };

    reset_state();
    $error = run_newgroup('alt.created', $encoded[0][1], 'UTF-7', 'doit', 0);
    check(
        $error eq ''
          && !@checked
          && @logs == 1
          && scalar($logs[0] =~ /Line break in description/),
        'a decoded LF is rejected before the local hook', $error,
    );
    check(
        !@commands
          && !@locks
          && slurp($INN::Config::newsgroups) eq $base_newsgroups,
        'a permissive local hook cannot allow a second record',
    );

    reset_state();
    @checked = ();
    $error = run_newgroup('alt.created', 'Local rules.', 'utf-8', 'doit', 0);
    check(
        $error eq ''
          && @checked == 1
          && $checked[0] eq 'Local rules.'
          && @commands == 1,
        'the local hook still checks ordinary descriptions', $error,
    );
}

# A partial list would tell docheckgroups to remove the omitted group.
for my $case (@encoded) {
    my ($break, $description) = @$case;
    my $body = "alt.keep\tKeep.\nalt.existing\t$description\n";
    for my $action (qw(doit mail)) {
        reset_state();
        run_checkgroups($body, $action, '');
        my $label = "checkgroups $action with decoded $break";
        check(
            @logs == 1 && scalar(
                $logs[0] =~ /Line break in description for alt[.]existing/
            ),
            "$label logs the affected group", join("\n", @logs),
        );
        check(!@lists && !@mail, "$label rejects the whole list");
    }
}

my $valid = "alt.keep\tKeep.\nalt.existing\tUpdated.";
run_checkgroups("$valid\n", 'doit', '');
check(
    @lists == 1 && $lists[0] eq $valid,
    'the next valid checkgroups reaches the local handler intact',
);

reset_state();
run_checkgroups("$valid\nalt.omit\t$encoded[0][1]\n", 'doit', '^alt[.]omit$');
check(
    @lists == 1 && $lists[0] eq $valid && !@logs,
    'a dropped group does not invalidate the remaining list',
);

exit($failures ? 1 : 0);
