#! /bin/sh
#
# Test suite for xmalloc and friends.
#
# The canonical version of this file is maintained in the rra-c-util package,
# which can be found at <https://www.eyrie.org/~eagle/software/rra-c-util/>.
#
# Written by Russ Allbery <eagle@eyrie.org>
# Copyright 2000-2001, 2006, 2014, 2016, 2019-2020
#     Russ Allbery <eagle@eyrie.org>
# Copyright 2008-2010, 2012
#     The Board of Trustees of the Leland Stanford Junior University
#
# Permission is hereby granted, free of charge, to any person obtaining a
# copy of this software and associated documentation files (the "Software"),
# to deal in the Software without restriction, including without limitation
# the rights to use, copy, modify, merge, publish, distribute, sublicense,
# and/or sell copies of the Software, and to permit persons to whom the
# Software is furnished to do so, subject to the following conditions:
#
# The above copyright notice and this permission notice shall be included in
# all copies or substantial portions of the Software.
#
# THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
# IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
# FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
# THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
# LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
# FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
# DEALINGS IN THE SOFTWARE.
#
# SPDX-License-Identifier: MIT

. "$C_TAP_SOURCE/tap/libtap.sh"
cd "$C_TAP_BUILD/lib"

# Run an xmalloc test.  Takes the description, the expected exit status, the
# output, and the arguments.
ok_xmalloc () {
    local desc w_status w_output output status
    desc="$1"
    shift
    w_status="$1"
    shift
    w_output="$1"
    shift
    output=`strip_colon_error ./xmalloc "$@" 2>&1`
    status=$?
    if [ $status = $w_status ] && [ x"$output" = x"$w_output" ] ; then
        ok "$desc" true
    elif [ "$status" = 2 ] && [ "$3" != fail ] ; then
        diag "$output"
        skip "no data limit support"
    else
        diag "saw: ($status) $output"
        diag "not: ($w_status) $w_output"
        ok "$desc" false
    fi
}

# Skip this test suite unless maintainer-mode tests are enabled.  All of the
# failures in automated testing have been problems with the assumptions around
# memory allocation or problems with the test suite, not problems with the
# underlying xmalloc code.
if [ -z "$AUTHOR_TESTING" ] ; then
    skip_all 'xmalloc tests only run for author'
fi

# Total tests.
plan 41

# First run the tests expected to succeed.
ok_xmalloc "malloc small"       0 "" "m" "21"       "0"
ok_xmalloc "malloc large"       0 "" "m" "30000000" "0"
ok_xmalloc "malloc zero"        0 "" "m" "0"        "0"
ok_xmalloc "realloc small"      0 "" "r" "21"       "0"
ok_xmalloc "realloc large"      0 "" "r" "30000000" "0"
ok_xmalloc "reallocarray small" 0 "" "y" "20"       "0"
ok_xmalloc "reallocarray large" 0 "" "y" "30000000" "0"
ok_xmalloc "strdup small"       0 "" "s" "21"       "0"
ok_xmalloc "strdup large"       0 "" "s" "30000000" "0"
ok_xmalloc "strndup small"      0 "" "n" "21"       "0"
ok_xmalloc "strndup large"      0 "" "n" "30000000" "0"
ok_xmalloc "calloc small"       0 "" "c" "24"       "0"
ok_xmalloc "calloc large"       0 "" "c" "30000000" "0"
ok_xmalloc "asprintf small"     0 "" "a" "24"       "0"
ok_xmalloc "asprintf large"     0 "" "a" "30000000" "0"
ok_xmalloc "vasprintf small"    0 "" "v" "24"       "0"
ok_xmalloc "vasprintf large"    0 "" "v" "30000000" "0"

# Fail the allocation inside each wrapper after its input is ready. Check
# the default and custom handlers, including the size and caller location.
check_failure () {
    local name lower upper line
    name=$1
    lower=$2
    upper=$3
    line=$4
    ok_xmalloc "$name fail" 1 "failed to $name 32 bytes at xmalloc.c line $line" \
        "$lower" 32 fail
    ok_xmalloc "$name custom" 1 "$name 32 xmalloc.c $line" "$upper" 32 fail
}

check_failure malloc m M 43
check_failure realloc r R 73
check_failure reallocarray y Y 103
check_failure strdup s S 135
check_failure strndup n N 182
check_failure calloc c C 207
check_failure asprintf a A 232
check_failure vasprintf v V 252

# Check that each wrapper retries after a returning error handler.
ok_xmalloc "malloc retry"       0 "malloc 21 xmalloc.c 43" "m" 21 retry
ok_xmalloc "realloc retry"      0 "realloc 32 xmalloc.c 73" "r" 32 retry
ok_xmalloc "reallocarray retry" 0 "reallocarray 32 xmalloc.c 103" \
    "y" 32 retry
ok_xmalloc "strdup retry" 0 "strdup 64 xmalloc.c 135" "s" 64 retry
ok_xmalloc "strndup retry" 0 "strndup 20 xmalloc.c 182" "n" 20 retry
ok_xmalloc "calloc retry" 0 "calloc 24 xmalloc.c 207" "c" 24 retry
ok_xmalloc "asprintf retry" 0 "asprintf 30 xmalloc.c 232" "a" 30 retry
ok_xmalloc "vasprintf retry" 0 "vasprintf 35 xmalloc.c 252" "v" 35 retry
