##########################################################################
# Modern HTML style for innreport.
#
# innreport writes this style instead of its classic XHTML pages when
# html_style is set to "modern" in innreport.conf.  The parsing of the logs
# and the meaning of every section stay in innreport and innreport_inn.pm:
# innreport evaluates each section of innreport-display.conf into a plain
# table structure (see Section_Table in innreport) and hands it here.  This
# module only turns those structures into pages.
#
# Pages are single HTML5 files with an embedded style sheet and inline SVG
# charts.  They use no JavaScript and load no external files, so they can
# be copied, mailed or archived as they are.  Light and dark themes follow
# the browser setting.
#
# The module also keeps innreport-history.db, a small text file in the
# HTML directory with one line of headline numbers per report, which feeds
# the summary cards and the trend charts.
#
# See innreport documentation for more information.
##########################################################################

package innreport_html5;
use strict;
use warnings;

my @unique_hash_keys_unused = qw(nnrp_tls top);    # perltidy -wuk

# Sections are shown under these headings, in this order.  Each section
# name of innreport-display.conf is matched against the patterns in turn
# and goes under the first heading that matches.
my @SECTION_GROUPS = (
    ['Overview', qr/^prog_type$/],
    [
        'Incoming feeds',
        qr/^(?:innd_connect|innd_incoming_vol|inn_flow|innd_no_permission
               |innd_max_conn|innd_too_many|inn_unwanted|rnews_|ihave_site
               |sendme_site|batcher)/x,
    ],
    ['Outgoing feeds', qr/^(?:innfeed_(?!timer)|nntplink_|innx)/],
    ['Readers', qr/^nnrpd_(?!timer)/],
    [
        'Filters and spam',
        qr/^(?:cleanfeed|innd_perl|innd_python|nocem|postfilter)/,
    ],
    [
        'Control messages',
        qr/^(?:innd_control|innd_newgroup|innd_changegroup|innd_rmgroup
               |controlchan)/x,
    ],
    ['Server and storage', qr/./],
);

# Summary cards, in display order.  Each card shows one value of
# innreport_inn::daily_totals (or one derived from them, see
# derived_totals), its change against the previous report and a sparkline
# of the last 30 reports.
#   key    value to show
#   label  card title
#   kind   "count", "bytes" or "pct" (a percentage, compared in points)
#   down   true when a lower value is better (drawn green when it falls)
my @CARDS = (
    { key => 'in_accepted', label   => 'Articles accepted', kind  => 'count' },
    { key => 'acceptance', label    => 'Acceptance', kind         => 'pct' },
    { key => 'in_bytes', label      => 'Incoming volume', kind    => 'bytes' },
    { key => 'out_accepted', label  => 'Articles sent', kind      => 'count' },
    { key => 'nnrp_sessions', label => 'Reader sessions', kind    => 'count' },
    { key => 'tls_share', label     => 'TLS per connection', kind => 'pct' },
    {
        key   => 'auth_fail',
        label => 'Failed logins',
        kind  => 'count',
        down  => 1,
    },
);

# Trend charts of the index page.  Each chart draws one or more history
# values; "class" picks the colour from the style sheet.
my @TRENDS = (
    {
        title  => 'Incoming articles',
        kind   => 'count',
        series => [
            { key => 'in_accepted', name => 'Accepted', class => 's0' },
            { key => 'in_refused', name  => 'Refused', class  => 's1' },
            { key => 'in_rejected', name => 'Rejected', class => 's2' },
        ],
    },
    {
        title  => 'Volume',
        kind   => 'bytes',
        series => [
            { key => 'in_bytes', name  => 'Incoming', class => 's0' },
            { key => 'out_bytes', name => 'Outgoing', class => 's1' },
        ],
    },
    {
        title  => 'Readers',
        kind   => 'count',
        series => [
            { key => 'nnrp_sessions', name => 'Sessions', class => 's0' },
            {
                key   => 'nnrp_articles', name => 'Articles read',
                class => 's1',
            },
        ],
    },
    {
        title  => 'TLS per connection',
        kind   => 'pct',
        series => [{ key => 'tls_share', name => 'TLS', class => 's0' }],
    },
);

# A table goes full width when its first column holds text longer than
# this, or when it has more columns than $NARROW_COLUMNS.  Other tables
# are paired side by side.
my $NARROW_TEXT = 28;
my $NARROW_COLUMNS = 4;

my @MONTHS = qw(Jan Feb Mar Apr May Jun Jul Aug Sep Oct Nov Dec);

my $HISTORY_HEADER = '# innreport-history v1';

# Marks around the links to the previous and next reports in the navigation
# of a report, filled by update_report.
my $PREV_MARKS = '<!--prev--><!--/prev-->';
my $NEXT_MARKS = '<!--next--><!--/next-->';

##########################################################################
# Small helpers.
##########################################################################

# Escape text for HTML content and attribute values.
sub escape($) {
    my $s = shift;
    $s = '' unless defined $s;
    $s =~ s/&/&amp;/g;
    $s =~ s/</&lt;/g;
    $s =~ s/>/&gt;/g;
    $s =~ s/"/&quot;/g;
    return $s;
}

# Turn a title taken from innreport.conf, which may hold HTML markup and
# entities, into HTML text without markup: tags are removed, entities are
# kept, and other special characters are escaped.
sub title_html($) {
    my $s = shift;
    $s =~ s/<.*?>//g;
    $s =~ s/&(?!#?\w+;)/&amp;/g;
    $s =~ s/</&lt;/g;
    $s =~ s/>/&gt;/g;
    $s =~ s/"/&quot;/g;
    return $s;
}

# Insert thousands separators: 1234567 becomes 1,234,567.
sub commify($) {
    my $n = shift;
    my ($sign, $int, $rest) = $n =~ m/^(-?)(\d+)(.*)$/;
    return $n unless defined $int;
    1 while $int =~ s/^(\d+)(\d{3})/$1,$2/;
    return $sign . $int . $rest;
}

# Format a value as given by @CARDS and @TRENDS kinds.
sub format_value($$) {
    my ($kind, $v) = @_;
    return '-' unless defined $v;
    return sprintf('%.1f%%', $v) if $kind eq 'pct';
    return format_bytes($v) if $kind eq 'bytes';
    return commify(sprintf('%.0f', $v));
}

# Size in bytes to "12.3 MB".
sub format_bytes($) {
    my $v = shift;
    my @units = qw(bytes KB MB GB TB);
    my $u = 0;
    while ($v >= 1024 && $u < $#units) {
        $v /= 1024;
        $u++;
    }
    return $u ? sprintf('%.1f %s', $v, $units[$u]) : "$v bytes";
}

# Number for a chart axis whose ticks are $step apart, with the decimals
# needed to tell the ticks apart exactly, and without trailing zeros: 62.5,
# then 125 for a step of 62.5.
sub format_tick($$) {
    my ($v, $step) = @_;
    my $decimals = 0;
    while ($decimals < 9) {
        my $n = $step * 10**$decimals;
        last if $n >= 1 && abs($n - sprintf('%.0f', $n)) < 1e-6 * $n;
        $decimals++;
    }
    my $s = sprintf('%.*f', $decimals, $v);
    $s =~ s/\.?0+$// if $decimals;
    return commify($s);
}

# Short number for chart axes: 1500 becomes 1.5k.  The ticks of the axis are
# $step apart.
sub format_axis($$$) {
    my ($kind, $v, $step) = @_;
    return format_tick($v, $step) . '%' if $kind eq 'pct';
    return '0' unless $v;
    my ($base, @units)
      = $kind eq 'bytes'
      ? (1024, ' bytes', ' KB', ' MB', ' GB', ' TB')
      : (1000, '', 'k', 'M');
    my $unit = 1;
    while ($v / $unit >= $base && @units > 1) {
        $unit *= $base;
        shift @units;
    }
    return format_tick($v / $unit, $step / $unit) . $units[0];
}

# "2026-12-06" to "Dec 6".
sub short_date($) {
    my $date = shift;
    my ($m, $d) = $date =~ m/^\d{4}-(\d\d)-(\d\d)$/;
    return $date if !$d || $m < 1 || $m > 12 || $d < 1 || $d > 31;
    return $MONTHS[$m - 1] . ' ' . ($d + 0);
}

# Round a chart maximum up to 1, 2, 2.5 or 5 times a power of ten, so that
# the axis ticks are round numbers.
sub nice_max($) {
    my $v = shift;
    return 1 if $v <= 0;
    my $e = 10**int(log($v) / log(10));
    foreach my $m (0.5, 1, 2, 2.5, 5, 10) {
        return $m * $e if $v <= $m * $e;
    }
    return 10 * $e;
}

# Add the values computed from other totals: the acceptance ratio and the
# number of TLS negotiations per reader connection.  Takes and returns a
# hash reference.
sub derived_totals($) {
    my $r = shift;
    if (defined $r->{'in_accepted'} && ($r->{'in_offered'} || 0) > 0) {
        $r->{'acceptance'} = $r->{'in_accepted'} * 100 / $r->{'in_offered'};
    }
    if (defined $r->{'nnrp_tls'} && ($r->{'nnrp_sessions'} || 0) > 0) {
        # This can exceed 100%, like the ratio of the TLS sessions section:
        # a session started before the report can negotiate TLS during it.
        $r->{'tls_share'} = $r->{'nnrp_tls'} * 100 / $r->{'nnrp_sessions'};
    }
    return $r;
}

##########################################################################
# SVG charts.  Each function returns an <svg> element with a viewBox, so
# charts scale with the page.  Colours come from the style sheet.
##########################################################################

# Return an SVG path through the given points, drawn as a monotone cubic
# curve (Fritsch-Carlson): smooth, but it never overshoots the data, so a
# flat stretch stays flat and the curve never dips below zero.
#   $xs, $ys  references to lists of coordinates, x increasing
sub smooth_path($$) {
    my ($xs, $ys) = @_;
    my $n = @$xs;
    return '' unless $n;
    my $path = sprintf('M%.1f %.1f', $xs->[0], $ys->[0]);
    return $path . sprintf(' L%.1f %.1f', $xs->[0] + 0.1, $ys->[0])
      if $n == 1;

    # Slopes of the segments, then tangents at each point.
    my (@d, @m);
    for my $i (0 .. $n - 2) {
        my $dx = $xs->[$i + 1] - $xs->[$i];
        push @d, $dx ? ($ys->[$i + 1] - $ys->[$i]) / $dx : 0;
    }
    $m[0] = $d[0];
    $m[$n - 1] = $d[$n - 2];
    for my $i (1 .. $n - 2) {
        if ($d[$i - 1] * $d[$i] <= 0) {
            $m[$i] = 0;
        } else {
            $m[$i] = ($d[$i - 1] + $d[$i]) / 2;
        }
    }
    # Limit the tangents so that each segment stays monotone.
    for my $i (0 .. $n - 2) {
        if ($d[$i] == 0) {
            $m[$i] = $m[$i + 1] = 0;
            next;
        }
        my $alpha = $m[$i] / $d[$i];
        my $beta = $m[$i + 1] / $d[$i];
        my $h = $alpha * $alpha + $beta * $beta;
        if ($h > 9) {
            my $t = 3 / sqrt($h);
            $m[$i] = $t * $alpha * $d[$i];
            $m[$i + 1] = $t * $beta * $d[$i];
        }
    }
    for my $i (0 .. $n - 2) {
        my $dx = ($xs->[$i + 1] - $xs->[$i]) / 3;
        $path .= sprintf(
            ' C%.1f %.1f %.1f %.1f %.1f %.1f',
            $xs->[$i] + $dx,
            $ys->[$i] + $m[$i] * $dx,
            $xs->[$i + 1] - $dx,
            $ys->[$i + 1] - $m[$i + 1] * $dx,
            $xs->[$i + 1], $ys->[$i + 1],
        );
    }
    return $path;
}

# A small trend line for a summary card: the 7-report rolling average of
# the values, as a smooth line over a light area.
sub svg_spark(@) {
    my @values = @_;
    return '' if @values < 2;
    my @avg;
    for my $i (0 .. $#values) {
        my $from = $i > 5 ? $i - 6 : 0;
        my ($sum, $n) = (0, 0);
        for my $j ($from .. $i) {
            $sum += $values[$j];
            $n++;
        }
        push @avg, $sum / $n;
    }
    my ($min, $max) = ($avg[0], $avg[0]);
    foreach (@avg) {
        $min = $_ if $_ < $min;
        $max = $_ if $_ > $max;
    }
    my $range = $max - $min || 1;
    my (@x, @y);
    for my $i (0 .. $#avg) {
        push @x, $i * 120 / $#avg;
        push @y, 29 - ($avg[$i] - $min) / $range * 26;
    }
    my $line = smooth_path(\@x, \@y);
    return
      '<svg class="spark" viewBox="0 0 120 32" preserveAspectRatio="none"'
      . ' aria-hidden="true">'
      . "<path class=\"area\" d=\"$line L120 32 L0 32 Z\"/>"
      . "<path class=\"ln\" d=\"$line\"/></svg>";
}

# Vertical bar chart, used for values by hour.
#   $title   chart title, for accessibility
#   $unit    name of the values, shown on the axis
#   $labels  reference to the list of bar labels
#   $values  reference to the list of values
sub svg_bars($$$$) {
    my ($title, $unit, $labels, $values) = @_;
    my ($w, $h, $left, $right, $top, $bottom) = (1080, 240, 56, 8, 14, 28);
    my $n = @$values;
    return '' unless $n;
    my $max = 0;
    foreach (@$values) { $max = $_ if $_ > $max }
    $max = nice_max($max);
    my $plot_w = $w - $left - $right;
    my $plot_h = $h - $top - $bottom;
    my $slot = $plot_w / $n;
    my $svg
      = "<svg viewBox=\"0 0 $w $h\" role=\"img\">"
      . '<title>'
      . escape($title)
      . '</title>';

    # Grid lines and axis labels at a quarter of the maximum.
    for my $i (0 .. 4) {
        my $y = $top + $plot_h - $plot_h * $i / 4;
        my $v = $max * $i / 4;
        $svg .= sprintf(
            '<line class="grid" x1="%d" x2="%d" y1="%.1f" y2="%.1f"/>',
            $left, $w - $right, $y, $y,
        );
        my $tick = format_tick($v, $max / 4);
        $svg .= sprintf(
            '<text class="tick" x="%d" y="%.1f" text-anchor="end">%s</text>',
            $left - 6, $y + 4, $tick,
        );
    }
    $svg .= sprintf(
        '<text class="tick" x="%d" y="%d">%s</text>',
        $left, $top - 3, escape($unit),
    );

    # Bars, each with a tooltip.  Show at most about 24 x labels.
    my $every = int(($n + 23) / 24) || 1;
    for my $i (0 .. $n - 1) {
        my $v = $values->[$i] || 0;
        my $bh = $plot_h * $v / $max;
        my $x = $left + $i * $slot + $slot * 0.15;
        my $label = escape($labels->[$i]);
        my $shown = $v == int($v) ? commify($v) : sprintf('%.2f', $v);
        $svg .= sprintf(
            '<rect class="bar" x="%.1f" y="%.1f" width="%.1f" height="%.1f"'
              . ' rx="2"><title>%s: %s</title></rect>',
            $x, $top + $plot_h - $bh, $slot * 0.7, $bh, $label, $shown,
        );
        next if $i % $every;
        $svg .= sprintf(
'<text class="tick" x="%.1f" y="%d" text-anchor="middle">%s</text>',
            $left + ($i + 0.5) * $slot, $h - 8, $label,
        );
    }
    return $svg . '</svg>';
}

# Horizontal stacked bars, one bar per server, used for the share of
# accepted, refused and rejected articles of each peer.
#   $title   chart title, for accessibility
#   $keys    reference to the list of bar labels (server names)
#   $series  reference to a list of { name, values } hashes
sub svg_stacked($$$) {
    my ($title, $keys, $series) = @_;
    my ($w, $label_w, $row, $top) = (1080, 280, 24, 4);
    my $n = @$keys;
    return '' unless $n && @$series;
    my $max = 0;
    for my $i (0 .. $n - 1) {
        my $t = 0;
        $t += $_->{'values'}[$i] || 0 foreach @$series;
        $max = $t if $t > $max;
    }
    $max ||= 1;
    my $h = $top + $n * $row + 4;
    my $svg
      = "<svg viewBox=\"0 0 $w $h\" role=\"img\">"
      . '<title>'
      . escape($title)
      . '</title>';
    for my $i (0 .. $n - 1) {
        my $y = $top + $i * $row;
        my $name = $keys->[$i];
        if (length($name) > 40) {
            # Do not leave half of a UTF-8 character at the cut.
            $name = substr($name, 0, 38);
            $name =~ s/[\xC0-\xFF][\x80-\xBF]*\z//;
            $name .= '...';
        }
        $svg .= sprintf(
'<text class="tick hl" x="%d" y="%.1f" text-anchor="end">%s</text>',
            $label_w - 10, $y + $row / 2 + 4, escape($name),
        );
        my $x = $label_w;
        for my $s (0 .. $#$series) {
            my $v = $series->[$s]{'values'}[$i] || 0;
            next unless $v;
            my $bw = ($w - $label_w - 8) * $v / $max;
            $svg .= sprintf(
                '<rect class="s%d" x="%.1f" y="%.1f" width="%.1f" height="%d">'
                  . '<title>%s, %s: %s</title></rect>',
                $s % 4, $x, $y + 4, $bw, $row - 8, escape($keys->[$i]),
                escape($series->[$s]{'name'}), commify($v),
            );
            $x += $bw;
        }
    }
    return $svg . '</svg>';
}

# Line chart of history values over time, for the index page.
#   $chart    one entry of @TRENDS
#   $history  reference to the list of history records, oldest first
sub svg_lines($$) {
    my ($chart, $history) = @_;
    my ($w, $h, $left, $right, $top, $bottom) = (1080, 250, 64, 12, 14, 28);
    my $n = @$history;
    return '' if $n < 2;
    my $max = 0;
    foreach my $s (@{ $chart->{'series'} }) {
        foreach my $r (@$history) {
            my $v = $r->{ $s->{'key'} };
            $max = $v if defined $v && $v > $max;
        }
    }
    if ($chart->{'kind'} eq 'pct') {
        $max = $max > 100 ? nice_max($max) : 100;
    } elsif ($chart->{'kind'} eq 'bytes') {
        # Round in the unit the axis shows, so that ticks read 10 MB, not
        # 10.5 MB.
        my $unit = 1;
        $unit *= 1024 while $max / $unit >= 1024;
        $max = nice_max($max / $unit) * $unit;
    } else {
        $max = nice_max($max);
    }
    my $plot_w = $w - $left - $right;
    my $plot_h = $h - $top - $bottom;
    my $svg
      = "<svg viewBox=\"0 0 $w $h\" role=\"img\">"
      . '<title>'
      . escape($chart->{'title'})
      . '</title>';
    for my $i (0 .. 4) {
        my $y = $top + $plot_h - $plot_h * $i / 4;
        $svg .= sprintf(
            '<line class="grid" x1="%d" x2="%d" y1="%.1f" y2="%.1f"/>',
            $left, $w - $right, $y, $y,
        );
        $svg .= sprintf(
            '<text class="tick" x="%d" y="%.1f" text-anchor="end">%s</text>',
            $left - 6, $y + 4,
            format_axis($chart->{'kind'}, $max * $i / 4, $max / 4),
        );
    }
    # About six date labels along the bottom.
    my $every = int(($n + 5) / 6) || 1;
    for (my $i = 0; $i < $n; $i += $every) {
        $svg .= sprintf(
'<text class="tick" x="%.1f" y="%d" text-anchor="middle">%s</text>',
            $left + $plot_w * $i / ($n - 1), $h - 8,
            escape(short_date($history->[$i]{'date'})),
        );
    }
    foreach my $s (@{ $chart->{'series'} }) {
        my (@x, @y);
        for my $i (0 .. $n - 1) {
            my $v = $history->[$i]{ $s->{'key'} };
            next unless defined $v;
            push @x, $left + $plot_w * $i / ($n - 1);
            push @y, $top + $plot_h - $plot_h * $v / $max;
        }
        next unless @x;
        $svg
          .= '<path class="tl '
          . $s->{'class'} . '" d="'
          . smooth_path(\@x, \@y) . '"/>';
    }
    return $svg . '</svg>';
}

# Colour key under a chart, as HTML.
sub chart_key(@) {
    my @items = @_;    # list of [ class, name ]
    my $html = '<div class="key">';
    foreach my $i (@items) {
        $html
          .= '<span><i class="'
          . $i->[0]
          . '"></i>'
          . escape($i->[1])
          . '</span>';
    }
    return $html . '</div>';
}

##########################################################################
# Page parts.
##########################################################################

# Colours of the light and dark themes.
my $LIGHT_THEME = <<'EOF';
 --bg:#f7f7f4;--card:#fff;--ink:#1b1f23;--muted:#5d646c;--line:#dfe1dc;
 --grid:#e9eae6;--s0:#2450c8;--s1:#cf8200;--s2:#b81f3a;--s3:#2f93d1;
 --good:#2c7a3f;--bad:#b3361e;--chip:#eef1f8
EOF
my $DARK_THEME = <<'EOF';
 --bg:#14171a;--card:#1c2024;--ink:#e8eaec;--muted:#9aa2aa;--line:#2d3237;
 --grid:#262b30;--s0:#5b86f5;--s1:#cc8f1a;--s2:#e0405f;--s3:#3fa0dc;
 --good:#6cc082;--bad:#e8735c;--chip:#1f2533
EOF

# Style sheet shared by all pages.  $theme is "light" or "dark" to always
# use that theme, or anything else to follow the setting of the browser.
sub css($) {
    my $theme = shift || 'auto';
    my $colours;
    if ($theme eq 'light') {
        $colours = ":root{color-scheme:light;\n$LIGHT_THEME}\n";
    } elsif ($theme eq 'dark') {
        $colours = ":root{color-scheme:dark;\n$DARK_THEME}\n";
    } else {
        $colours
          = ":root{color-scheme:light dark;\n$LIGHT_THEME}\n"
          . "\@media (prefers-color-scheme:dark){:root{\n$DARK_THEME}}\n";
    }
    # The theme switch in the header of each page (see theme_switch)
    # overrides this choice in browsers that support :has().
    $colours
      .= ":root:has(#theme-auto:checked){color-scheme:light dark;\n"
      . "$LIGHT_THEME}\n"
      . "\@media (prefers-color-scheme:dark){"
      . ":root:has(#theme-auto:checked){\n$DARK_THEME}}\n"
      . ":root:has(#theme-light:checked){color-scheme:light;\n$LIGHT_THEME}\n"
      . ":root:has(#theme-dark:checked){color-scheme:dark;\n$DARK_THEME}\n";

    # Pages are always printed light, on a white background.  The rule for
    # :root stays apart, as a browser that does not know :has() drops the
    # whole rule that names it.
    $colours
      .= "\@media print{:root{color-scheme:light;\n$LIGHT_THEME}\n"
      . ':root:has(#theme-auto:checked),:root:has(#theme-light:checked),'
      . ':root:has(#theme-dark:checked){'
      . "color-scheme:light;\n$LIGHT_THEME}}\n";
    return
      "/* innreport modern style: system fonts, CSS variables, light\n"
      . "   and dark themes, no scripts. */\n"
      . $colours
      . css_rules();
}

# Style sheet rules common to both themes.
sub css_rules() {
    return <<'EOF';
*{box-sizing:border-box;min-width:0}
body{margin:0;background:var(--bg);color:var(--ink);
 font:15px/1.5 system-ui,-apple-system,"Segoe UI",Roboto,"Helvetica Neue",
 Arial,sans-serif}
a{color:var(--s0)}
.wrap{max-width:1180px;margin:0 auto;padding:0 max(4vw,14px)}
header.top{border-bottom:1px solid var(--line);background:var(--card)}
header.top .wrap{display:flex;flex-wrap:wrap;gap:8px 24px;
 align-items:baseline;justify-content:space-between;padding-block:18px}
h1{font-size:clamp(22px,3vw,30px);line-height:1.15;margin:0}
.range{color:var(--muted);margin:4px 0 0}
nav.days{display:flex;gap:14px;font-size:14px;white-space:nowrap}
.side{display:flex;flex-direction:column;align-items:flex-end;gap:8px}
.theme{display:none;position:relative;border:1px solid var(--line);
 border-radius:999px;font-size:12.5px;overflow:hidden;margin:0}
@supports selector(:has(*)){.theme{display:inline-flex}}
.theme input{position:absolute;opacity:0;pointer-events:none}
.theme label{padding:1px 10px;cursor:pointer;color:var(--muted)}
.theme input:checked+label{background:var(--chip);color:var(--ink);
 font-weight:600}
.theme input:focus-visible+label{outline:2px solid var(--s0);
 outline-offset:-2px}
@media (forced-colors:active){.theme input:checked+label{
 outline:1px solid;outline-offset:-3px}}
.cards{display:grid;gap:12px;margin:22px 0;
 grid-template-columns:repeat(auto-fit,minmax(min(100%,170px),1fr))}
.card{background:var(--card);border:1px solid var(--line);
 border-radius:10px;padding:14px 16px}
.card .k{font-size:13px;color:var(--muted)}
.card .v{font-size:clamp(22px,2.6vw,28px);font-weight:700;line-height:1.2;
 font-variant-numeric:tabular-nums}
.card .d{font-size:13px;font-variant-numeric:tabular-nums}
span.bar{display:inline-block;width:56px;height:6px;margin-left:8px;
 vertical-align:middle;border-radius:3px;background:var(--line);
 overflow:hidden}
span.bar i{display:block;height:100%;background:var(--s0)}
.tag{display:inline-block;font-size:11.5px;line-height:1.4;padding:0 7px;
 border:1px solid var(--s1);border-radius:999px;color:var(--muted);
 white-space:nowrap}
.up{color:var(--good)}.down{color:var(--bad)}.flat{color:var(--muted)}
.spark{width:100%;height:30px;margin-top:8px;overflow:visible}
.spark .ln{fill:none;stroke:var(--s0);stroke-width:1.75;
 stroke-linejoin:round;stroke-linecap:round;vector-effect:non-scaling-stroke}
.spark .area{fill:var(--s0);opacity:.1}
.status{background:var(--chip);border:1px solid var(--line);
 border-radius:10px;padding:12px 16px;display:flex;flex-wrap:wrap;
 gap:6px 26px;font-size:14px}
.status .ok::before,.status .warn::before{content:"";display:inline-block;
 width:8px;height:8px;border-radius:50%;margin-right:6px}
.status .ok::before{background:var(--good)}
.status .warn::before{background:var(--bad)}
.toc{columns:5 170px;column-gap:24px;margin:18px 0 6px;font-size:13px}
.toc div{margin-bottom:10px;break-inside:avoid}
.toc ul{list-style:none;margin:0;padding:0}
.toc .g{margin:0 0 2px;color:var(--muted);font-size:11.5px;font-weight:600;
 text-transform:uppercase;letter-spacing:.04em}
.toc a{color:var(--ink);text-decoration:none}
.toc a:hover,.toc a:focus{color:var(--s0);text-decoration:underline}
h2{font-size:19px;margin:34px 0 10px;padding-bottom:6px;
 border-bottom:2px solid var(--ink)}
details.sec{background:var(--card);border:1px solid var(--line);
 border-radius:10px;margin:12px 0;padding:0 16px}
details.sec>summary{cursor:pointer;padding:12px 0;font-weight:600}
details.sec>summary .n{font-weight:400;color:var(--muted);font-size:14px;
 margin-left:8px}
.sec .body{padding-bottom:14px}
.fig{margin:6px 0 12px}
.fig svg{width:100%;height:auto;display:block}
.fig .grid{stroke:var(--grid);stroke-width:1}
.fig .tick{fill:var(--muted);font-size:11px}
.fig .hl{fill:var(--ink);font-size:12px}
.fig .bar,.s0{fill:var(--s0)}.s1{fill:var(--s1)}.s2{fill:var(--s2)}
.s3{fill:var(--s3)}
.fig path.tl{fill:none;stroke-width:2.25;stroke-linecap:round}
.fig path.s0{stroke:var(--s0)}.fig path.s1{stroke:var(--s1)}
.fig path.s2{stroke:var(--s2)}.fig path.s3{stroke:var(--s3)}
.key{display:flex;flex-wrap:wrap;gap:4px 16px;font-size:13px;
 color:var(--muted);margin:6px 0 0}
.key i{display:inline-block;width:10px;height:10px;border-radius:2px;
 margin-right:6px;vertical-align:-1px}
.key i.s0{background:var(--s0)}.key i.s1{background:var(--s1)}
.key i.s2{background:var(--s2)}.key i.s3{background:var(--s3)}
.scroll{overflow-x:auto}
table{border-collapse:collapse;width:100%;font-size:14px;
 font-variant-numeric:tabular-nums}
th,td{padding:6px 10px;border-bottom:1px solid var(--line);text-align:left;
 white-space:nowrap}
thead th{background:var(--card);font-size:12.5px;color:var(--muted);
 font-weight:600;border-bottom:1px solid var(--ink)}
td.n,th.n{text-align:right}
td.t{white-space:normal;overflow-wrap:anywhere}
tr.grp td{font-weight:600;background:var(--chip)}
tr.sub td{color:var(--muted)}
tfoot td{font-weight:700;border-top:1px solid var(--ink);border-bottom:0}
details.more>summary{cursor:pointer;color:var(--s0);font-size:14px;
 padding:8px 0}
.two{display:grid;gap:0 12px;
 grid-template-columns:repeat(auto-fit,minmax(min(100%,420px),1fr))}
pre.log{white-space:pre-wrap;overflow-wrap:anywhere;font-size:12.5px}
.note{color:var(--muted);font-size:13px;margin:4px 0 10px}
footer{color:var(--muted);font-size:13px;padding:30px 0 40px}
@media print{details.sec{border:0}body{background:#fff}.theme{display:none}}
EOF
}

# Start of a page, up to and including the opening of <body>.  The title
# is HTML text (see title_html).
sub page_head($$;$) {
    my ($title, $page, $mark) = @_;
    return
      "<!DOCTYPE html>\n"
      . ($mark || '')
      . "<html lang=\"en\">\n<head>\n"
      . '<meta charset="'
      . escape($page->{'encoding'} || 'UTF-8') . "\">\n"
      . "<meta name=\"viewport\" content=\"width=device-width,"
      . " initial-scale=1\">\n"
      . "<meta name=\"generator\" content=\"innreport from "
      . escape($page->{'version'}) . "\">\n"
      . '<title>'
      . $title
      . "</title>\n"
      . "<style>\n"
      . css($page->{'theme'})
      . "</style>\n</head>\n<body>\n"
      . ($page->{'header_html'} || '');
}

# End of a page: footer line, optional footer text and file, </html>.
sub page_foot($) {
    my $page = shift;
    my $html = '<footer>Generated by innreport from '
      . escape($page->{'version'}) . '.';
    $html .= ' ' . $page->{'footer'} if $page->{'footer'};
    $html .= "</footer>\n</main>\n" . ($page->{'footer_html'} || '');
    $html .= "<!-- Running time: " . escape($page->{'running_time'}) . " -->\n"
      if defined $page->{'running_time'};
    return $html . "</body>\n</html>\n";
}

# Switch between the automatic, light and dark themes, made of radio
# buttons that the style sheet reacts to, so that it needs no script.  The
# choice is not remembered: each page starts with the configured theme (the
# form only stops browsers from restoring the last choice on reload).  The
# switch is only shown in browsers that support :has().
sub theme_switch($) {
    my $theme = shift || 'auto';
    $theme = 'auto' unless $theme =~ m/^(light|dark)$/;
    my $html = '<form class="theme" autocomplete="off" role="radiogroup"'
      . ' aria-label="Theme">';
    foreach my $t (qw(auto light dark)) {
        $html
          .= "<input type=\"radio\" name=\"theme\" id=\"theme-$t\""
          . ($t eq $theme ? ' checked' : '')
          . "><label for=\"theme-$t\">"
          . ucfirst($t)
          . '</label>';
    }
    return $html . '</form>';
}

# Header bar with the title (HTML text), the period, links to other
# reports and the theme switch.
#   $links  reference to a list of [ href, text ] (href may be undef)
#   $theme  configured theme, checked in the switch
sub page_header($$$$) {
    my ($title, $subtitle, $links, $theme) = @_;
    my $html
      = '<header class="top"><div class="wrap"><div><h1>'
      . $title
      . '</h1><p class="range">'
      . $subtitle
      . '</p></div><div class="side">';
    if (grep { ref $_ } @$links) {
        $html .= '<nav class="days" aria-label="Reports">';
        foreach my $l (@$links) {
            # A plain string is markup to copy as it is.
            if (!ref $l) {
                $html .= $l;
                next;
            }
            $html
              .= defined $l->[0]
              ? '<a href="' . escape($l->[0]) . '">' . $l->[1] . '</a>'
              : '<span class="flat">' . $l->[1] . '</span>';
        }
        $html .= '</nav>';
    }
    return
      $html
      . theme_switch($theme)
      . "</div></div></header>\n<main class=\"wrap\">\n";
}

# Summary cards for the latest record of the history.
#   $history  reference to the list of history records, oldest first; the
#             last one is the report being shown
#   $graph    whether to draw the sparklines
sub summary_cards($$) {
    my ($history, $graph) = @_;
    return '' unless @$history;
    my $cur = $history->[-1];
    my $prev = @$history > 1 ? $history->[-2] : undef;
    my $html = '';
    foreach my $card (@CARDS) {
        my $key = $card->{'key'};
        my $v = $cur->{$key};
        next unless defined $v;

        # Skip cards for things this server does not do at all.
        my $seen = 0;
        foreach my $r (@$history) {
            $seen = 1 if $r->{$key};
        }
        next unless $seen;

        my $kind = $card->{'kind'};
        $html
          .= '<div class="card"><div class="k">'
          . escape($card->{'label'})
          . '</div><div class="v">'
          . format_value($kind, $v)
          . '</div>';
        if ($prev && defined $prev->{$key}) {
            my $diff = $v - $prev->{$key};
            my $when = 'vs ' . escape(short_date($prev->{'date'}));
            my ($class, $text);
            if (sprintf('%.1f', $diff) == 0) {
                ($class, $text) = ('flat', "no change $when");
            } else {
                my $better = $card->{'down'} ? $diff < 0 : $diff > 0;
                $class = $better ? 'up' : 'down';
                my $arrow = $diff > 0 ? '&#9650;' : '&#9660;';
                my $amount;
                if ($kind eq 'pct') {
                    $amount = sprintf('%.1f pts', abs($diff));
                } elsif ($prev->{$key}) {
                    $amount = sprintf(
                        '%.1f%%', abs($diff)
                          * 100
                          / $prev->{$key},
                    );
                } else {
                    $amount = format_value($kind, abs($diff));
                }
                $text = "$arrow $amount $when";
            }
            $html .= "<div class=\"d $class\">$text</div>";
        }
        my @last;
        foreach my $r (@$history) {
            push @last, $r->{$key} if defined $r->{$key};
        }
        splice(@last, 0, @last - 30) if @last > 30;
        $html .= ($graph ? svg_spark(@last) : '') . '</div>';
    }
    return $html
      ? "<section class=\"cards\" aria-label=\"Summary\">$html"
      . "</section>\n"
      : '';
}

# The innd status panel, from the hash returned by read_status.
sub status_panel($) {
    my $st = shift;
    return '' unless $st;
    my $mode = $st->{'mode'} || 'unknown';
    my $class = $mode =~ m/^running/ ? 'ok' : 'warn';
    my @items
      = ("<span class=\"$class\"><b>innd " . escape($mode) . '</b></span>');
    push @items, 'Started ' . escape($st->{'started'})
      if $st->{'started'};
    push @items,
      sprintf(
          'Peers %d &middot; %d active, %d sleeping connections',
          $st->{'peers'}, $st->{'active'}, $st->{'sleeping'},
      ) if defined $st->{'peers'};
    my @filters;
    foreach my $f (qw(Perl Python)) {
        push @filters, "$f " . ($st->{ lc $f } eq 'enabled' ? 'on' : 'off')
          if defined $st->{ lc $f };
    }
    push @items, 'Filters: ' . join(', ', @filters) if @filters;
    push @items,
      sprintf(
          'Open channels: %s offered, %s accepted',
          commify($st->{'offered'}), commify($st->{'accepted'}),
      ) if defined $st->{'offered'} && defined $st->{'accepted'};
    push @items, 'Status as of ' . escape($st->{'updated'})
      if $st->{'updated'};
    return
      '<section class="status" aria-label="innd status"><span>'
      . join('</span><span>', @items)
      . "</span></section>\n";
}

# Return the number of rows of a section table.
sub table_rows($) {
    my $t = shift;
    return $t->{'count'} if defined $t->{'count'};
    return scalar(@{ $t->{'rows'} }) unless $t->{'groups'};
    my $n = 0;
    $n += @{ $_->{'rows'} } foreach @{ $t->{'groups'} };
    return $n;
}

# Does a cell hold a number (possibly a percentage, size or time)?
sub is_numeric($) {
    my $c = shift;
    return $c =~ m/^[-+]?[\d.,:]+\s*(?:%|[KMGT]?B|bytes)?$/ ? 1 : 0;
}

# Is this section small enough to sit beside another one?  It is not when
# it has charts, groups, many columns, or long text in any column.
sub is_narrow($) {
    my $t = shift;
    return 0 if @{ $t->{'graphs'} } || $t->{'groups'};
    return 0 if @{ $t->{'columns'} } > $NARROW_COLUMNS;
    foreach my $r (@{ $t->{'rows'} }) {
        foreach my $c (@$r) {
            return 0 if length($c) > $NARROW_TEXT && !is_numeric($c);
        }
    }
    return 1;
}

# Write one table row.  Cells holding numbers are aligned to the right and
# get thousands separators; other cells, like the first one, are text that
# may wrap.
#   $cells   reference to the list of cells
#   $class   class of the row, or ''
#   $t       for body rows, the section table: percentages then get a bar,
#            and a first cell listed in its "badges" hash gets that label
sub table_row($$;$) {
    my ($cells, $class, $t) = @_;
    my $html = $class ? "<tr class=\"$class\">" : '<tr>';
    for my $i (0 .. $#$cells) {
        my $c = defined $cells->[$i] ? $cells->[$i] : '';
        my $numeric = $i > 0 && is_numeric($c);
        my $pct;
        ($pct) = $c =~ m/^(\d+(?:\.\d+)?)%$/ if $t && $numeric;
        $c = commify($c) if $numeric && $c =~ m/^-?\d+(?:\.\d+)?%?$/;
        my $tdclass = $numeric ? 'n' : ($i == 0 || length($c) > 12 ? 't' : '');
        my $text = escape($c);
        # Values above 100% (such as ratios) are drawn as a full bar.
        if (defined $pct) {
            $pct = 100 if $pct > 100;
            $text
              .= "<span class=\"bar\"><i style=\"width:$pct%\"></i></span>";
        }
        $text .= ' <span class="tag">' . escape($t->{'badges'}{$c}) . '</span>'
          if $t && $i == 0 && $t->{'badges'} && $t->{'badges'}{$c};
        $html
          .= ($tdclass ? "<td class=\"$tdclass\">" : '<td>') . $text . '</td>';
    }
    return $html . "</tr>\n";
}

# Turn the "TOTAL: 12" first cell of total rows into "Total: 12".
sub total_cells($) {
    my $cells = shift;
    my @c = @$cells;
    $c[0] =~ s/^TOTAL:\s*/Total: / if @c && defined $c[0];
    return \@c;
}

# Write the table of a section, folding rows past "top" away.
sub section_table($) {
    my $t = shift;
    my $head = '<thead><tr>';
    my $i = 0;
    foreach my $c (@{ $t->{'columns'} }) {
        $head .= ($i++ ? '<th class="n">' : '<th>') . escape($c) . '</th>';
    }
    $head .= "</tr></thead>\n";
    my $html = '<div class="scroll"><table>' . $head;

    # Build the body rows: grouped tables (double in innreport-display.conf)
    # get a heading row per group and an optional subtotal row.
    my @rows;
    if ($t->{'groups'}) {
        foreach my $g (@{ $t->{'groups'} }) {
            my $width = @{ $t->{'columns'} };
            # Like the text report, a group only lists its first "top" rows.
            my $label = escape($g->{'label'});
            my $shown = @{ $g->{'rows'} };
            $label
              .= ' <span class="n">(top '
              . commify($shown) . ' of '
              . commify($g->{'count'})
              . ')</span>'
              if defined $g->{'count'} && $g->{'count'} > $shown;
            push @rows,
              "<tr class=\"grp\"><td colspan=\"$width\">$label</td></tr>\n";
            push @rows, table_row($_, '', $t) foreach @{ $g->{'rows'} };
            push @rows, table_row(total_cells($g->{'subtotal'}), 'sub')
              if $g->{'subtotal'};
        }
    } else {
        push @rows, table_row($_, '', $t) foreach @{ $t->{'rows'} };
    }
    my $top = $t->{'top'};
    my $foot
      = $t->{'total'}
      ? '<tfoot>' . table_row(total_cells($t->{'total'}), '') . '</tfoot>'
      : '';
    if ($t->{'groups'} || $top < 0 || @rows <= $top) {
        return
          $html
          . '<tbody>'
          . join('', @rows)
          . "</tbody>$foot"
          . "</table></div>\n";
    }

    # Too many rows: show "top" of them, and the rest in a folded table.
    # innreport only evaluates a limited number of rows past "top"; the
    # others are only counted.
    my @shown = splice(@rows, 0, $top);
    my $more = @rows;
    my $note = '';
    my $left = table_rows($t) - $top - $more;
    $note
      = '<p class="note">'
      . commify($left)
      . ' more '
      . ($left == 1 ? 'row is' : 'rows are')
      . " not shown.</p>\n"
      if $left > 0;
    return
      $html
      . '<tbody>'
      . join('', @shown)
      . "</tbody>$foot</table></div>\n"
      . '<details class="more"><summary>Show '
      . commify($more)
      . " more</summary>\n<div class=\"scroll\"><table>$head<tbody>"
      . join('', @rows)
      . "</tbody></table></div>$note</details>\n";
}

# Write the charts of a section.
sub section_graphs($) {
    my $t = shift;
    my $html = '';
    foreach my $g (@{ $t->{'graphs'} }) {
        if ($g->{'type'} eq 'bars') {
            $html .= '<div class="fig">' . svg_bars(
                $g->{'title'}, $g->{'unit'}, $g->{'labels'},
                $g->{'values'},
            ) . "</div>\n";
        } elsif ($g->{'type'} eq 'stacked') {
            my @key;
            my $s = 0;
            push @key, ['s' . ($s++ % 4), $_->{'name'}]
              foreach @{ $g->{'series'} };
            $html
              .= '<div class="fig">'
              . svg_stacked($g->{'title'}, $g->{'keys'}, $g->{'series'})
              . chart_key(@key)
              . "</div>\n";
        }
    }
    return $html;
}

# Write one section as a foldable block.
sub section_block($) {
    my $t = shift;
    my $title = $t->{'title'};
    $title =~ s/\s*:\s*$//;
    my $rows = table_rows($t);
    my $count = $rows == 1 ? '1 row' : commify($rows) . ' rows';
    return
      '<details class="sec" id="'
      . escape($t->{'name'})
      . '" open>'
      . '<summary>'
      . escape($title)
      . "<span class=\"n\">$count</span>"
      . "</summary>\n<div class=\"body\">\n"
      . section_graphs($t)
      . section_table($t)
      . "</div></details>\n";
}

##########################################################################
# History file.
##########################################################################

# Encode and decode history values, which may not hold white space or "=".
sub _enc($) {
    my $s = shift;
    $s =~ s/([%=\s])/sprintf('%%%02X', ord($1))/ge;
    return $s;
}

sub _dec($) {
    my $s = shift;
    $s =~ s/%([\dA-Fa-f]{2})/chr(hex($1))/ge;
    return $s;
}

# Identity of a history record: its report file name when it holds the
# date (archived reports), so that several reports of a day are all kept,
# or else its date.
sub record_id($) {
    my $r = shift;
    return $r->{'file'}
      if defined $r->{'file'} && $r->{'file'} =~ m/\.\d+\.\d+\.\d+-/;
    return $r->{'date'};
}

# Order of history records: by date, then by report file name.
sub record_cmp($$) {
    my ($x, $y) = @_;
    return $x->{'date'} cmp $y->{'date'}
      || ($x->{'file'} || '') cmp ($y->{'file'} || '');
}

# Return the records of reports earlier than that of $record, in the same
# order.  A report with no date in its file name can be a day already archived
# written again, which it does not compare with.
sub earlier_records($$) {
    my ($history, $record) = @_;
    my $archived = record_id($record) eq $record->{'file'};
    return grep {
        record_cmp($_, $record) < 0
          && ($archived || $_->{'date'} ne $record->{'date'})
    } @$history;
}

# Is this the date of a day, as YYYY-MM-DD?
sub valid_date($) {
    my $date = shift;
    my ($y, $m, $d) = $date =~ m/^(\d{4})-(\d\d)-(\d\d)$/;
    return 0 if !$d || $m < 1 || $m > 12;
    my @days = (31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31);
    $days[1] = 29 if $y % 4 == 0 && ($y % 100 != 0 || $y % 400 == 0);
    return $d <= $days[$m - 1] ? 1 : 0;
}

# Return a reference to the usable records of a list, with the derived
# values added.  Records without a date or a report file name, such as a
# damaged last line of the history file, are left out, as well as values
# that are not numbers.
sub valid_records($) {
    my $records = shift;
    my @valid;
    foreach my $r (@$records) {
        next unless defined $r->{'date'} && valid_date($r->{'date'});
        next unless defined $r->{'file'} && length $r->{'file'};
        my %r = ('date' => $r->{'date'}, 'file' => $r->{'file'});
        foreach my $k (keys %$r) {
            next unless defined $r->{$k};
            $r{$k} = $r->{$k}
              if $r->{$k} =~ m/^-?\d+(?:\.\d+)?(?:[eE][-+]?\d+)?$/;
        }
        push @valid, derived_totals(\%r);
    }
    return \@valid;
}

# Read the history file and return a reference to its records, oldest
# first.  Each record is a hash of the key=value pairs of one line, with
# the derived values added.  A missing file gives an empty list.
sub read_history($) {
    my $file = shift;
    my @records;
    return \@records unless -e $file;
    open(my $fh, '<', $file) || die "Error: can't read $file\n";
    while (my $line = <$fh>) {
        next if $line =~ m/^\s*(#|$)/;
        my %r;
        foreach my $pair (split(' ', $line)) {
            my ($k, $v) = split(/=/, $pair, 2);
            $r{$k} = _dec($v) if defined $v;
        }
        push @records, \%r;
    }
    close $fh;
    @records = sort { record_cmp($a, $b) } @{ valid_records(\@records) };
    return \@records;
}

# Write the records back, keeping the last $cycle of them (all with 0).
# Keys are written in the given order, then any other key in alphabetical
# order.  Derived values are not stored.  The file is replaced atomically.
sub write_history($$$$) {
    my ($file, $records, $order, $cycle) = @_;
    my @keep = @$records;
    splice(@keep, 0, @keep - $cycle) if $cycle > 0 && @keep > $cycle;
    my $new = "$file.new";
    open(my $fh, '>', $new) || die "Error: can't write $new\n";
    print $fh "$HISTORY_HEADER\n";
    foreach my $r (@keep) {
        my @pairs = ('date=' . _enc($r->{'date'}));
        my %known = map { $_ => 1 } @$order;
        foreach my $k (@$order, sort grep { !$known{$_} } keys %$r) {
            next if $k =~ m/^(date|acceptance|tls_share)$/;
            next unless defined $r->{$k};
            push @pairs, $k . '=' . _enc($r->{$k});
        }
        print $fh join(' ', @pairs), "\n";
    }
    if (!close($fh)) {
        unlink($new);
        die "Error: can't write $new\n";
    }
    if (!rename($new, $file)) {
        unlink($new);
        die "Error: can't rename $new to $file\n";
    }
}

# Add to the history the past reports it does not have, such as those written
# in the classic style, which only updates innreport.db.
#   $records  reference to the records of the history
#   $past     reference to the records rebuilt from innreport.db
# Returns a reference to all the records, oldest first.
sub merge_history($$) {
    my ($records, $past) = @_;
    my %known = map { record_id($_) => 1 } @$records;
    my @all = (
        @$records,
        grep { !$known{ record_id($_) } } @{ valid_records($past) },
    );
    @all = sort { record_cmp($a, $b) } @all;
    return \@all;
}

# Add a record to the history file, replacing any record of the same
# report (see record_id).
#   $file    path of the history file
#   $record  reference to a hash with at least "date" (YYYY-MM-DD)
#   $order   reference to the list of keys, in the order to store them
#   $cycle   number of records to keep, 0 for all
#   $past    reference to the records rebuilt from innreport.db
# Returns the updated list of records, oldest first.
sub update_history($$$$$) {
    my ($file, $record, $order, $cycle, $past) = @_;
    my $records = merge_history(read_history($file), $past);
    my %r = %$record;
    my $id = record_id(\%r);
    @$records = grep { record_id($_) ne $id } @$records;
    push @$records, derived_totals(\%r);
    @$records = sort { record_cmp($a, $b) } @$records;
    write_history($file, $records, ['file', @$order], $cycle);
    splice(@$records, 0, @$records - $cycle)
      if $cycle > 0 && @$records > $cycle;
    return $records;
}

##########################################################################
# innd status file.
##########################################################################

# The peer line of the innd status: "(peers: 3, active-cxns: 2, ...)".
my $CXNS_RE = qr/^\(peers: (\d+), active-cxns: (\d+), sleeping-cxns: (\d+)\)/;

# Parse the status file innd writes every "status" seconds (see the status
# and htmlstatus parameters in inn.conf).  Returns a hash reference, or
# undef when no readable file at most a day old is found.
#   @files  candidate paths; the newest file is tried first, as the other
#           one is left behind when htmlstatus is changed
sub read_status(@) {
    my @files = grep { defined $_ && -f $_ && -r _ } @_;
    foreach my $file (sort { -M $a <=> -M $b } @files) {
        next if -M $file > 1;
        open(my $fh, '<', $file) || next;
        my %st;
        my $global = 0;
        my $is_html = $file =~ m/\.html$/;
        while (my $line = <$fh>) {
            $line =~ s/<[^>]*>//g if $is_html;
            if ($line =~ m/^pid \d+ started (.+?)\s*$/) {
                $st{'started'} = $1;
            } elsif ($line =~ m/^Updated: (.+?)\s*$/) {
                $st{'updated'} = $1;
            } elsif ($line =~ $CXNS_RE) {
                @st{ qw(peers active sleeping) } = ($1, $2, $3);
            } elsif ($line =~ m/^Mode: (.+?)\s*$/) {
                $st{'mode'} = $1;
            } elsif ($line =~ m/^\s*(Perl|Python) filtering: (\w+)/) {
                $st{ lc $1 } = $2;
            } elsif ($line =~ m/^global \(process\)/) {
                $global = 1;
            } elsif ($global && $line =~ m/^\s*(offered|accepted): (\d+)/) {
                $st{$1} = $2;
            } elsif ($global && $line =~ m/^\s*$/) {
                $global = 0;
            }
        }
        close $fh;
        return \%st if $st{'mode'};
    }
    return;
}

##########################################################################
# Pages.
##########################################################################

# Read the mark write_report puts on the second line of a report.  Returns the
# date of the report, as in its history record, and whether it was written with
# charts, or an empty list for a page written by another style.
sub report_mark($) {
    my $file = shift;
    open(my $fh, '<', $file) || return;
    my $line = <$fh>;
    $line = <$fh> if defined $line;
    close $fh;
    return unless defined $line;
    return $line =~ m/^<!--innreport date=(\S+) graph=([01])-->$/;
}

# Is the report of a history record still there?  Without archiving, all
# reports have the same file name, and a later one may have overwritten it.
sub report_exists($$) {
    my ($dir, $record) = @_;
    my $file = "$dir/$record->{'file'}";
    return -e $file if record_id($record) eq $record->{'file'};
    my ($date) = report_mark($file);
    return defined $date && $date eq $record->{'date'};
}

# Write the daily report page.
#   $file  path of the page
#   $page  reference to a hash with:
#     title, version, first_date, last_date   texts for the header
#     index        file name of the index page, or undef
#     history      records for the summary cards, oldest first, ending
#                  with the current report
#     status       hash from read_status, or undef
#     tables       section tables from innreport's Section_Table, in order
#     unknown      { lines => [...], total => N } or undef
#     server       name of the server, or undef
#     graph        whether charts are wanted
#     header_html, footer_html, footer, running_time   optional extras
sub write_report($$) {
    my ($file, $page) = @_;
    my $title = title_html($page->{'title'});
    my $history = $page->{'history'} || [];
    my ($name) = $file =~ m{([^/]+)$};

    # Link to the index.  Only archived reports, whose file names hold their
    # date, also link to the previous and next ones (see update_links).
    my @links;
    push @links, [$page->{'index'}, 'All reports'] if $page->{'index'};
    @links = ($PREV_MARKS, @links, $NEXT_MARKS)
      if $name =~ m/\.\d+\.\d+\.\d+-/;
    my $subtitle = escape("$page->{'first_date'} to $page->{'last_date'}");
    $subtitle .= ' &middot; ' . escape($page->{'server'})
      if $page->{'server'};
    $subtitle .= ' &middot; ' . escape($page->{'version'});
    my $html = page_head(
        "$title: " . escape($page->{'first_date'}),
        $page,
        sprintf(
            "<!--innreport date=%s graph=%d-->\n",
            $history->[-1]{'date'}, $page->{'graph'} ? 1 : 0,
        ),
      )
      . page_header(
          $title,
          $subtitle,
          \@links,
          $page->{'theme'},
      )
      . summary_cards($history, $page->{'graph'})
      . status_panel($page->{'status'});

    # Clients listed in the group walkers section are marked as such in the
    # readers section.  Only the walkers shown in that section (or folded
    # under it) are known here.  The tables are copied, not changed.
    my %walkers;
    foreach my $t (@{ $page->{'tables'} }) {
        next unless $t->{'name'} eq 'nnrpd_walker';
        $walkers{ $_->[0] } = 'group walker' foreach @{ $t->{'rows'} };
    }
    my @tables = map {
        $_->{'name'} eq 'nnrpd_groups' && %walkers
          ? { %$_, 'badges' => \%walkers }
          : $_
    } @{ $page->{'tables'} };

    # Contents, then the sections under their group headings.
    my (%by_group, @toc);
    foreach my $t (@tables) {
        foreach my $g (@SECTION_GROUPS) {
            next unless $t->{'name'} =~ $g->[1];
            push @{ $by_group{ $g->[0] } }, $t;
            last;
        }
    }
    my $body = '';
    foreach my $g (@SECTION_GROUPS) {
        my $list = $by_group{ $g->[0] } || next;
        $body .= '<h2>' . escape($g->[0]) . "</h2>\n";
        push @toc, [$g->[0]];
        my @pending;    # narrow tables waiting for a neighbour
        foreach my $t (@$list) {
            my $sec_title = $t->{'title'};
            $sec_title =~ s/\s*:\s*$//;
            # The contents leave out any explanation in parentheses.
            (my $link = $sec_title) =~ s/\s*\(.*\)$//;
            push @{ $toc[-1] },
              '<li><a href="#'
              . escape($t->{'name'}) . '">'
              . escape($link)
              . '</a></li>';
            if (is_narrow($t)) {
                push @pending, $t;
                next unless @pending == 2;
                $body
                  .= "<div class=\"two\">\n"
                  . join('', map { section_block($_) } @pending)
                  . "</div>\n";
                @pending = ();
            } else {
                $body .= section_block($_) foreach @pending;
                @pending = ();
                $body .= section_block($t);
            }
        }
        $body .= section_block($_) foreach @pending;
    }
    my $unknown = $page->{'unknown'};
    if ($unknown && @{ $unknown->{'lines'} }) {
        push @toc,
          ['Other', '<li><a href="#unrecognize">Unknown log lines</a></li>'];
        my $n = @{ $unknown->{'lines'} };
        $body
          .= "<h2>Unknown log lines</h2>\n"
          . '<details class="sec" id="unrecognize"><summary>'
          . 'Unknown entries from news log file<span class="n">'
          . (
              $n < $unknown->{'total'}
              ? 'first ' . commify($n) . ' of ' . commify($unknown->{'total'})
              : commify($n)
              . ($n == 1 ? ' line' : ' lines')
          )
          . "</span></summary>\n<div class=\"body\"><pre class=\"log\">"
          . join("\n", map { escape($_) } @{ $unknown->{'lines'} })
          . "</pre></div></details>\n";
    }
    # The contents list the sections in small columns, one per heading.
    if (@toc) {
        $html .= '<nav class="toc" aria-label="Sections">';
        my $n = 0;
        foreach my $g (@toc) {
            my ($group, @items) = @$g;
            $n++;
            $html
              .= "<div><p class=\"g\" id=\"toc-$n\">"
              . escape($group)
              . "</p><ul aria-labelledby=\"toc-$n\">"
              . join('', @items)
              . '</ul></div>';
        }
        $html .= "</nav>\n";
    }
    $html .= $body . page_foot($page);

    open(my $fh, '>', $file) || die "Error: can't open $file\n";
    print $fh $html;
    close($fh) || die "Error: can't write $file\n";
}

# Link the archived report $name and its neighbours to each other, once it
# is written and old reports are deleted.  The oldest report left is updated
# too, because the report it linked to may be gone.  Only the reports of the
# history file that still exist are linked, without those of the classic
# style, which have no such links.  When a report is written out of order, the
# cards of the next one are updated to compare with it.
#   $dir    HTML directory
#   $name   file name of the report just written
sub update_links($$) {
    my ($dir, $name) = @_;
    my $history = read_history("$dir/innreport-history.db");
    my @reports = grep {
        record_id($_) eq $_->{'file'} && report_mark("$dir/$_->{'file'}")
    } @$history;
    my %wanted = (0 => 1);
    my $written = @reports;
    for my $i (0 .. $#reports) {
        next unless $reports[$i]{'file'} eq $name;
        $written = $i;
        $wanted{$_} = 1 foreach ($i - 1, $i, $i + 1);
    }
    for my $i (0 .. $#reports) {
        next unless $wanted{$i};
        my $r = $reports[$i];
        my $cards;
        if ($i == $written + 1) {
            my (undef, $graph) = report_mark("$dir/$r->{'file'}");
            $cards
              = summary_cards([earlier_records($history, $r), $r], $graph);
        }
        update_report(
            "$dir/$r->{'file'}",
            $i > 0 ? $reports[$i - 1] : undef,
            $i < $#reports ? $reports[$i + 1] : undef,
            $cards,
        );
    }
}

# Set the links to the previous and next reports in the navigation of the
# report $file.  $prev and $next are history records, or undef for no link.
# $cards replaces the summary cards, unless it is undef or has fewer cards
# (the numbers of a record rebuilt from innreport.db are not complete).
# Reports without the marks (written by another style) are left alone.  The
# file is replaced atomically, keeping its permissions.
sub update_report($$$$) {
    my ($file, $prev, $next, $cards) = @_;
    open(my $in, '<', $file) || return;
    my $old = do { local $/; <$in> };
    close $in;
    my ($to_prev, $to_next) = ('', '');
    $to_prev
      = '<a href="'
      . escape($prev->{'file'})
      . '">&larr; '
      . escape(short_date($prev->{'date'})) . '</a>'
      if $prev;
    $to_next
      = '<a href="'
      . escape($next->{'file'}) . '">'
      . escape(short_date($next->{'date'}))
      . ' &rarr;</a>'
      if $next;
    my $html = $old;
    return
      unless $html =~ s{(<nav\ class="days"[^>]*><!--prev-->)[^\n]*?
                        (<!--/prev-->[^\n]*?<!--next-->)[^\n]*?
                        (<!--/next-->)}
                       {$1$to_prev$2$to_next$3}x;

    if ($cards && $html =~ m/^(<section class="cards"[^\n]*\n)/m) {
        my ($old_cards, $start) = ($1, $-[0]);
        my $count = () = $old_cards =~ m/<div class="card">/g;
        my $new_count = () = $cards =~ m/<div class="card">/g;
        substr($html, $start, length($old_cards), $cards)
          if $new_count >= $count;
    }
    return if $html eq $old;
    my $new = "$file.new";
    my $ok = open(my $out, '>', $new);

    if ($ok) {
        print $out $html;
        $ok = close($out);
        my $mode = (stat($file))[2];
        chmod($mode & oct('7777'), $new) if defined $mode;
        $ok &&= rename($new, $file);
    }
    if (!$ok) {
        unlink($new);
        warn "Warning: can't update the report links of $file\n";
    }
    return;
}

# Write the index page: summary cards for the latest report, trend charts
# and the list of reports grouped by month.
#   $file  path of the page
#   $page  reference to a hash with:
#     title, version   texts for the header
#     history          records, oldest first (see update_history)
#     current          record of the report just written, which may have been
#                      trimmed from the history
#     dir              HTML directory, to check which reports still exist
#     graph            whether charts are wanted
#     header_html, footer_html, footer, running_time   optional extras
sub write_index($$) {
    my ($file, $page) = @_;
    my $title = title_html($page->{'title'});
    my $history = $page->{'history'};

    # The header links to the newest report that still exists.  Without
    # archiving, that is the one just written, which may not be the newest of
    # the history.
    my @links;
    foreach my $r (reverse(@$history), $page->{'current'}) {
        next unless report_exists($page->{'dir'}, $r);
        my $text
          = $r->{'date'} eq $history->[-1]{'date'}
          ? 'Latest report'
          : escape(short_date($r->{'date'})) . ' report';
        @links = ([$r->{'file'}, "$text &rarr;"]);
        last;
    }
    my $html = page_head("$title: index", $page) . page_header(
        $title,
        @$history
        ? commify(scalar(@$history))
          . (@$history == 1 ? ' report' : ' reports')
          . ', latest '
          . escape(short_date($history->[-1]{'date'}))
        : 'No reports yet',
        \@links,
        $page->{'theme'},
    );
    if (@$history) {
        my $last = $history->[-1];
        $html .= summary_cards(
            [earlier_records($history, $last), $last], $page->{'graph'},
        );
    }

    # Trend charts: the last 30 reports open, the last year folded.
    my @recent = @$history > 30 ? @$history[-30 .. -1] : @$history;
    my @year = @$history > 365 ? @$history[-365 .. -1] : @$history;
    my $charts = '';
    foreach my $chart ($page->{'graph'} ? @TRENDS : ()) {
        my $any = 0;
        foreach my $s (@{ $chart->{'series'} }) {
            foreach my $r (@year) { $any = 1 if $r->{ $s->{'key'} } }
        }
        next unless $any;
        my @key
          = map { [$_->{'class'}, $_->{'name'}] } @{ $chart->{'series'} };
        my $id = lc $chart->{'title'};
        $id =~ s/\W+/-/g;
        $charts
          .= "<details class=\"sec\" id=\"trend-$id\" open><summary>"
          . escape($chart->{'title'})
          . '<span class="n">last '
          . scalar(@recent)
          . " reports</span></summary>\n"
          . '<div class="body"><div class="fig">'
          . svg_lines($chart, \@recent)
          . chart_key(@key)
          . "</div>\n";
        if (@year > @recent) {
            $charts
              .= '<details class="more"><summary>Last '
              . scalar(@year)
              . " reports</summary><div class=\"fig\">"
              . svg_lines($chart, \@year)
              . "</div></details>\n";
        }
        $charts .= "</div></details>\n";
    }
    $html .= "<h2>Trends</h2>\n$charts" if $charts && @$history > 1;

    # Reports by month, newest first; the newest month is open.
    my (%months, @order);
    foreach my $r (reverse @$history) {
        my ($ym) = $r->{'date'} =~ m/^(\d+-\d+)/;
        next unless $ym;
        push @order, $ym unless $months{$ym};
        push @{ $months{$ym} }, $r;
    }
    if (@order) {
        $html .= "<h2>Reports</h2>\n";
        my $first = 1;
        foreach my $ym (@order) {
            my ($y, $m) = split(/-/, $ym);
            my $list = $months{$ym};
            $html
              .= '<details class="sec"'
              . ($first ? ' open' : '')
              . '><summary>'
              . $MONTHS[$m - 1]
              . " $y<span class=\"n\">"
              . scalar(@$list)
              . (@$list == 1 ? ' report' : ' reports')
              . "</span></summary>\n<div class=\"body\"><div class=\"scroll\">"
              . '<table><thead><tr><th>Date</th><th class="n">Accepted</th>'
              . '<th class="n">Acceptance</th><th class="n">Volume</th>'
              . '<th class="n">Sent</th><th class="n">Reader sessions</th>'
              . "</tr></thead><tbody>\n";
            foreach my $r (@$list) {
                my $date = escape(short_date($r->{'date'}) . " $y");
                $date = '<a href="' . escape($r->{'file'}) . "\">$date</a>"
                  if report_exists($page->{'dir'}, $r);
                $html .= "<tr><td class=\"t\">$date</td>";
                foreach my $c (
                    ['count', 'in_accepted'], ['pct', 'acceptance'],
                    ['bytes', 'in_bytes'], ['count', 'out_accepted'],
                    ['count', 'nnrp_sessions'],
                ) {
                    $html .= '<td class="n">'
                      . format_value($c->[0], $r->{ $c->[1] }) . '</td>';
                }
                $html .= "</tr>\n";
            }
            $html .= "</tbody></table></div></div></details>\n";
            $first = 0;
        }
    }
    $html .= page_foot($page);

    open(my $fh, '>', $file) || die "Error: can't open $file\n";
    print $fh $html;
    close($fh) || die "Error: can't write $file\n";
}

1;
