dnl Test for a working C99 snprintf.
dnl
dnl Check for a working snprintf.  Some systems have an snprintf that doesn't
dnl nul-terminate if the buffer isn't large enough.  Others return -1 if the
dnl string doesn't fit into the buffer instead of returning the number of
dnl characters that would have been formatted.  Still others don't support
dnl NULL as the buffer argument (just to get a count of the formatted length).
dnl
dnl INN_FUNC_SNPRINTF requires C99 snprintf and vsnprintf.  When cross
dnl compiling, check that the test links and assume C99 semantics.
dnl
dnl The canonical version of this file was maintained (until 2020) in the
dnl rra-c-util package, available at
dnl <https://www.eyrie.org/~eagle/software/rra-c-util/>.
dnl
dnl Written by Russ Allbery <eagle@eyrie.org>
dnl Copyright 2006, 2008-2009
dnl     The Board of Trustees of the Leland Stanford Junior University
dnl
dnl Various bug fixes, code and documentation improvements since then
dnl in 2021, 2022, 2026.
dnl
dnl This file is free software; the authors give unlimited permission to copy
dnl and/or distribute it, with or without modifications, as long as this
dnl notice is preserved.
dnl
dnl SPDX-License-Identifier: FSFULLR

dnl Source used by INN_FUNC_SNPRINTF.
AC_DEFUN([_INN_FUNC_SNPRINTF_SOURCE], [[
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>

char buf[2] = {'?', '?'};

int
test(const char *format, ...)
{
    va_list args;
    int count;

    va_start(args, format);
    count = vsnprintf(buf, sizeof buf, format, args);
    va_end(args);
    return count;
}

int
main(void)
{
    return !(test("%jd", INTMAX_C(4294967297)) == 10
             && buf[0] == '4' && buf[1] == '\0'
             && snprintf(NULL, 0, "%s", "abcd") == 4);
}
]])

dnl The user-callable test.
AC_DEFUN([INN_FUNC_SNPRINTF],
[AC_CACHE_CHECK([for C99 snprintf and vsnprintf], [inn_cv_func_snprintf_works],
    [AC_RUN_IFELSE([AC_LANG_SOURCE([_INN_FUNC_SNPRINTF_SOURCE])],
        [inn_cv_func_snprintf_works=yes],
        [inn_cv_func_snprintf_works=no],
        [AC_LINK_IFELSE([AC_LANG_SOURCE([_INN_FUNC_SNPRINTF_SOURCE])],
            [inn_cv_func_snprintf_works=yes],
            [inn_cv_func_snprintf_works=no])])])
 AS_IF([test x"$inn_cv_func_snprintf_works" != xyes],
    [AC_MSG_ERROR([INN requires C99 snprintf and vsnprintf])])])
