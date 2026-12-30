dnl Probe for Python properties and, optionally, flags for embedding Python.
dnl
dnl Provides the following macros:
dnl
dnl INN_PROG_PYTHON
dnl     Checks for a specific Python version and sets the PYTHON environment
dnl     variable to the full path, or aborts the configure run if the version
dnl     of Python is not new enough or couldn't be found.  Marks PYTHON as a
dnl     substitution variable.
dnl
dnl INN_PYTHON_CHECK_MODULE
dnl     Checks for the existence of a Python module.  Runs the second argument
dnl     if it is present and the third argument if it is not.
dnl
dnl INN_LIB_PYTHON
dnl     Determines the flags required for embedding Python and sets
dnl     PYTHON_CPPFLAGS and PYTHON_LIBS.
dnl
dnl INN_PROG_PYTHON should generally be called before the other two macros.
dnl If it isn't, the PYTHON environment variable must be set in some other
dnl way.  (It cannot be run automatically via dependencies because it takes a
dnl mandatory minimum version argument, which should be provided by the
dnl calling configure script.)
dnl
dnl INN_LIB_PYTHON uses the sysconfig module to find the compiler and linker
dnl flags to use to embed Python.
dnl
dnl The canonical version of this file is maintained in the rra-c-util
dnl package, available at <https://www.eyrie.org/~eagle/software/rra-c-util/>.
dnl
dnl Copyright 2018, 2021-2022 Russ Allbery <eagle@eyrie.org>
dnl Copyright 2009, 2011, 2015, 2018, 2021, 2024
dnl     Julien ÉLIE <julien@trigofacile.com>
dnl Copyright 1998-2003 The Internet Software Consortium
dnl
dnl Permission to use, copy, modify, and distribute this software for any
dnl purpose with or without fee is hereby granted, provided that the above
dnl copyright notice and this permission notice appear in all copies.
dnl
dnl THE SOFTWARE IS PROVIDED "AS IS" AND ISC DISCLAIMS ALL WARRANTIES WITH
dnl REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
dnl MERCHANTABILITY AND FITNESS.  IN NO EVENT SHALL ISC BE LIABLE FOR ANY
dnl SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
dnl WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
dnl ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF OR
dnl IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
dnl
dnl SPDX-License-Identifier: ISC

dnl Command used to probe the Python version.
AC_DEFUN([_INN_PROG_PYTHON_CMD], [[
import sys

minimum = tuple(map(int, sys.argv[1].split(".")))
sys.exit(sys.version_info < minimum)
]])

dnl Check for the path to Python and ensure it meets our minimum version
dnl requirement (given as the argument).  Honor the $PYTHON environment
dnl variable, if set.
AC_DEFUN([INN_PROG_PYTHON],
[AC_ARG_VAR([PYTHON], [Location of Python interpreter])
 AS_IF([test x"$PYTHON" != x],
    [AS_IF([! test -x "$PYTHON"],
        [AC_MSG_ERROR([Python binary $PYTHON not found])])
     AS_IF([! "$PYTHON" -c '_INN_PROG_PYTHON_CMD()' '$1' >/dev/null 2>&1],
        [AC_MSG_ERROR([Python $1 or greater is required])])],
    [AC_CACHE_CHECK([for Python version $1 or later],
        [ac_cv_path_PYTHON],
        [AC_PATH_PROGS_FEATURE_CHECK([PYTHON], [python python3],
            [AS_IF(["$ac_path_PYTHON" -c '_INN_PROG_PYTHON_CMD()' '$1' \
                    >/dev/null 2>&1],
                [ac_cv_path_PYTHON="$ac_path_PYTHON"
                 ac_path_PYTHON_found=:])])])
     dnl The cached path can be that of an interpreter which is now too old.
     AS_IF([! "$ac_cv_path_PYTHON" -c '_INN_PROG_PYTHON_CMD()' '$1' \
            >/dev/null 2>&1],
        [AC_MSG_ERROR([Python $1 or greater is required])])
     PYTHON="$ac_cv_path_PYTHON"
     AC_SUBST([PYTHON])])])

dnl Check whether a given Python module can be loaded.  Runs the second
dnl argument if it can, and the third argument if it cannot.
AC_DEFUN([INN_PYTHON_CHECK_MODULE],
[AS_LITERAL_IF([$1], [], [m4_fatal([$0: requires literal arguments])])dnl
 AS_VAR_PUSHDEF([ac_Module], [inn_cv_python_module_$1])dnl
 AC_CACHE_CHECK([for Python module $1], [ac_Module],
    [AS_IF(["$PYTHON" -c 'import $1' >/dev/null 2>&1],
        [AS_VAR_SET([ac_Module], [yes])],
        [AS_VAR_SET([ac_Module], [no])])])
 AS_VAR_IF([ac_Module], [yes], [$2], [$3])
 AS_VAR_POPDEF([ac_Module])])

dnl Determine the flags used for embedding Python.
AC_DEFUN([INN_LIB_PYTHON],
[AC_SUBST([PYTHON_CPPFLAGS])
 AC_SUBST([PYTHON_LIBS])
 AC_MSG_CHECKING([for flags to link with Python])
 py_include=`$PYTHON -c 'import sysconfig; \
    print(sysconfig.get_paths("posix_prefix").get("include", ""))'`
 py_libdir=`$PYTHON -c 'import sysconfig; \
    print(" -L".join(sysconfig.get_config_vars("LIBDIR")))'`
 py_ldlibrary=`$PYTHON -c 'import sysconfig; \
    print(sysconfig.get_config_vars("LDLIBRARY")@<:@0@:>@)'`
 AS_IF([test -x "${PYTHON}-config"],
    [py_linkage=`${PYTHON}-config --libs 2>/dev/null`],
    [py_linkage=`$PYTHON -c 'import sysconfig;     \
        print(" ".join(sysconfig.get_config_vars(  \
            "LIBS", "LIBC", "LIBM", "BASEMODLIBS", \
            "LINKFORSHARED", "LDFLAGS")))'`])
 dnl A framework build on macOS reports the framework itself as LDLIBRARY,
 dnl which -l cannot name.  Its LIBDIR has a libpython link to the framework.
 AS_CASE([$py_ldlibrary],
    [*.framework/*],
    [py_ldlibrary=`$PYTHON -c 'import sysconfig; \
        print("libpython%s.dylib" % (sysconfig.get_config_var("LDVERSION") \
            or sysconfig.get_config_var("VERSION")))'`])
 PYTHON_CPPFLAGS="-isystem $py_include"
 py_libpython=`AS_ECHO(["$py_ldlibrary"]) \
    | sed -e 's/^lib//' -e 's/\.@<:@a-z@:>@*$//'`
 PYTHON_LIBS="-L$py_libdir -l$py_libpython $py_linkage"
 PYTHON_LIBS=`AS_ECHO(["$PYTHON_LIBS"]) | sed 's/ @<:@ \\t@:>@*/ /g'`
 AC_MSG_RESULT([$PYTHON_LIBS])
 inn_python_save_CPPFLAGS="$CPPFLAGS"
 inn_python_save_LIBS="$LIBS"
 CPPFLAGS="$PYTHON_CPPFLAGS $CPPFLAGS"
 LIBS="$PYTHON_LIBS $LIBS"
 AC_CHECK_HEADER([Python.h], [],
    [AC_MSG_FAILURE([unable to compile with Python.h])])
 AC_CHECK_FUNC([Py_Initialize], [],
    [AC_MSG_FAILURE([unable to link with Python library])])
 CPPFLAGS="$inn_python_save_CPPFLAGS"
 LIBS="$inn_python_save_LIBS"])
