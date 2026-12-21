#                                               -*- Autoconf -*-
# Process this file with autoconf to produce a configure script.

AC_PREREQ([2.69])
AC_INIT(sc, 0.1.1, flaming_buffalo@example.org)
AC_CONFIG_SRCDIR([cipher.c])
AC_CONFIG_HEADERS([config.h])
AC_CANONICAL_SYSTEM
AM_INIT_AUTOMAKE

# Checks for programs.
AC_PROG_CXX
AC_PROG_CC
AC_OPENMP

CFLAGS="$CFLAGS $OPENMP_CFLAGS"
CXXFLAGS="$CXXFLAGS $OPENMP_CFLAGS"

# Checks for libraries.
AC_CHECK_LIB([winscard], [main])
AM_CONDITIONAL([USING_PCSC], [ test "x$ac_cv_lib_winscard_main" = xno ])
AM_COND_IF([USING_PCSC], [
	PKG_PROG_PKG_CONFIG
	PKG_CHECK_MODULES([PCSC], [libpcsclite])
	AC_SUBST([PCSC_CFLAGS])
	AC_SUBST([PCSC_LIBS])
])

# Checks for header files.
AC_CHECK_HEADERS([inttypes.h stdint.h string.h unistd.h])

# Checks for typedefs, structures, and compiler characteristics.
AC_CHECK_HEADER_STDBOOL
AC_C_INLINE
AC_TYPE_INT32_T
AC_TYPE_INT64_T
AC_TYPE_UINT16_T
AC_TYPE_UINT32_T
AC_TYPE_UINT64_T
AC_TYPE_UINT8_T

# Checks for library functions.
AC_FUNC_STRTOD
AC_CHECK_FUNCS([clock_gettime memset mkdir sqrt strchr strerror strrchr strtoul strtoull])

AC_CONFIG_FILES([Makefile])
AC_OUTPUT
