/*
 * Portability wrapper around <stdbool.h>.
 *
 * Tell Perl that we already have bool before including its headers.
 *
 * Written by Russ Allbery <eagle@eyrie.org>
 * Copyright 2008, 2011
 *     The Board of Trustees of the Leland Stanford Junior University
 *
 * Copying and distribution of this file, with or without modification, are
 * permitted in any medium without royalty provided the copyright notice and
 * this notice are preserved.  This file is offered as-is, without any
 * warranty.
 *
 * SPDX-License-Identifier: FSFAP
 */

#ifndef PORTABLE_STDBOOL_H
#define PORTABLE_STDBOOL_H

#include <stdbool.h>

#ifndef HAS_BOOL
#    define HAS_BOOL 1
#endif

#endif /* !PORTABLE_STDBOOL_H */
