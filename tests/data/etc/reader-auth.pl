# Authentication hook for the nnrpd login tests.

use strict;
use warnings;

our %attributes;

sub authenticate {
    return (281, 'ok')
      if $attributes{username} eq 'reader'
      && $attributes{password} eq 'test-password';
    return (481, 'denied');
}

1;
