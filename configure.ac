# Copyright (C) 1999 Chris Bagwell (cbagwell@sprynet.com)
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the
# Free Software Foundation; either version 2 of the License, or (at your
# option) any later version.
#
# This program is distributed in the hope that it will be useful, but
# WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU General
# Public License for more details.
#
# You should have received a copy of the GNU General Public License along
# with this program; if not, write to the Free Software Foundation, Inc.,
# 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.

dnl Process this file with autoconf to produce a configure script.

AC_PREREQ([2.62])

# SoX DSD versions independently of sox_ng. See docs/UPSTREAM.md: the
# upstream base is recorded in the version string, not in this number, so
# that a sync from sox_ng does not move our release identity. On a sync,
# this conflicts against upstream's AC_INIT: keep ours, bump the base.
AC_INIT([sox_dsd], [2.0.0], [https://github.com/barstoolbluz/sox_dsd/issues])
AC_SUBST([SOX_DSD_UPSTREAM_BASE], [14.8.1])
AC_DEFINE([SOX_DSD_UPSTREAM_BASE], ["14.8.1"],
          [sox_ng release this tree was last synchronised with])

AC_CONFIG_MACRO_DIR([m4])

dnl Find target architecture
AC_CANONICAL_TARGET

dnl Don't insist on NEWS etc being present
AM_INIT_AUTOMAKE([foreign])
AM_SILENT_RULES([yes])

dnl create a config.h file (Automake will add -DHAVE_CONFIG_H)
AC_CONFIG_HEADERS([src/soxconfig.h])

dnl Check we have the right srcdir
AC_CONFIG_SRCDIR(sox.1)

dnl Checks for programs.
AC_PROG_CC
AM_PROG_CC_C_O

dnl Phase 01: a build capability, not a new CLI route. The known unsafe
 dnl backend flags must not silently enter a native-enabled build. The native
 dnl runtime guard also checks rounding/traps/FTZ per worker and per block.
AC_ARG_ENABLE([native-f64],
    [AS_HELP_STRING([--disable-native-f64],
        [build legacy SoX only; native binary64 DSP remains unavailable])],
    [enable_native_f64=$enableval], [enable_native_f64=yes])
AS_CASE([$enable_native_f64], [yes|no], [],
        [AC_MSG_ERROR([--enable-native-f64 accepts only yes or no])])

PCM_F64_STRICT_CFLAGS='-ffp-contract=off -fno-fast-math -fno-lto -fexcess-precision=standard -frounding-math -fno-unsafe-math-optimizations -fno-finite-math-only -fsigned-zeros -ftrapping-math'
AC_SUBST([PCM_F64_STRICT_CFLAGS])
AM_CONDITIONAL([NATIVE_F64], [test "x$enable_native_f64" = xyes])
if test "x$enable_native_f64" = xyes; then
    dnl Do not rewrite rate.c or ordinary SoX compilation policy. Refuse the
    dnl native capability when unsafe options would reach shared SRC/FIR.
    for pcm64_flag in $CC $CFLAGS $CPPFLAGS $LDFLAGS; do
        case "$pcm64_flag" in
          -Ofast|-ffast-math|-funsafe-math-optimizations|-fassociative-math|\
          -ffinite-math-only|-fno-signed-zeros|-fno-trapping-math|\
          -ffp-contract=fast|-ffp-contract=on|-freciprocal-math|\
          -fexcess-precision=fast|-fno-rounding-math|-flto|-flto=*|\
          -ffp-model=fast|-fno-honor-infinities|-fno-honor-nans)
            AC_MSG_ERROR([unsafe shared-backend option $pcm64_flag with native-f64; use safe flags or --disable-native-f64]) ;;
        esac
    done
    AC_MSG_CHECKING([for a strict IEEE binary64 compilation model])
    pcm64_saved_CFLAGS=$CFLAGS
    CFLAGS="$CFLAGS $PCM_F64_STRICT_CFLAGS"
    AC_COMPILE_IFELSE([AC_LANG_PROGRAM([[
#include <float.h>
#include <limits.h>
#if CHAR_BIT != 8 || FLT_RADIX != 2 || DBL_MANT_DIG != 53 || \
    DBL_MIN_EXP != -1021 || DBL_MAX_EXP != 1024 || FLT_EVAL_METHOD != 0
#error Unsupported native binary64 arithmetic model
#endif
#if defined(__FAST_MATH__) || defined(__FINITE_MATH_ONLY__) && __FINITE_MATH_ONLY__
#error Native binary64 must not use approximate/finite-only arithmetic
#endif
]], [[volatile double x=1.0, y=2.0; return (x+y)==3.0 ? 0 : 1;]])],
        [pcm64_strict_works=yes], [pcm64_strict_works=no])
    CFLAGS=$pcm64_saved_CFLAGS
    AC_MSG_RESULT([$pcm64_strict_works])
    if test "x$pcm64_strict_works" != xyes; then
        AC_MSG_ERROR([cannot verify the strict native binary64 compile model; use --disable-native-f64])
    fi
    AC_DEFINE([PCM_F64_NATIVE_ENABLED], [1],
              [Compiled native F64 DSP support, subject to per-worker runtime checks])
else
    AC_DEFINE([PCM_F64_NATIVE_ENABLED], [0],
              [Compiled native F64 DSP support, subject to per-worker runtime checks])
fi
AC_PROG_INSTALL
AC_PROG_LN_S

dnl Increase version when binary compatibility with previous version is broken
SHLIB_VERSION=5:0:0
AC_SUBST(SHLIB_VERSION)

AC_ARG_WITH(libltdl,
    AS_HELP_STRING([--without-libltdl],
        [Don't try to use libltdl for external dynamic library support]),
    with_libltdl=$withval, with_libltdl=default)

if test "$with_libltdl" = "default"; then
    dnl Default to no libltdl support when building only static libraries
    if test "$enable_shared" != "no"; then
        using_libltdl=yes
    else
        using_libltdl=no
    fi
    with_libltdl="yes"
else
    using_libltdl=$with_libltdl
fi

LT_INIT([dlopen win32-dll])
AC_SUBST(LIBTOOL_DEPS)

AC_ARG_WITH(dyn-default,AS_HELP_STRING([--with-dyn-default],[Default to loading optional formats dynamically]),opt_default=dyn,opt_default=yes)

AC_ARG_WITH(pkgconfigdir,
    AS_HELP_STRING([--with-pkgconfigdir],
                   [location to install .pc files or "no" to disable (default=$(libdir)/pkgconfig)]))

m4_ifndef([PKG_PROG_PKG_CONFIG], with_pkgconfigdir="no")

using_pkgconfig=no
if test "$with_pkgconfigdir" != "no"; then
    if test "$with_pkgconfigdir" = ""; then
        with_pkgconfigdir="\$(libdir)/pkgconfig"
    fi
    using_pkgconfig="yes"
    PKG_PROG_PKG_CONFIG
    pkgconfigdir=$with_pkgconfigdir
    AC_SUBST(pkgconfigdir)
fi
AM_CONDITIONAL(HAVE_PKGCONFIG, test x$using_pkgconfig = xyes)

using_win32_glob="no"
case $target in
  *mingw*)
  using_win32_glob="yes"
   ;;
esac
if test "$using_win32_glob" = yes; then
   AC_DEFINE([HAVE_WIN32_GLOB_H], 1, [Define to 1 to use win32 glob])
fi
AM_CONDITIONAL(HAVE_WIN32_GLOB, test x$using_win32_glob = xyes)

dnl Debugging
AC_MSG_CHECKING([whether to make a debug build])
AC_ARG_ENABLE(debug, AS_HELP_STRING([--enable-debug], [make a debug build]))
AC_MSG_RESULT($enable_debug)
if test "$enable_debug" = "yes"; then
    CFLAGS="$CFLAGS -g"
    if test "$GCC" = "yes"; then
        CFLAGS="$CFLAGS -ggdb"
    fi
else
    enable_debug=no
fi

dnl Extra CFLAGS if we have gcc
if test "$GCC" = "yes"; then
    AC_MSG_CHECKING([gcc version])
    gccver=$($CC -dumpversion)
    AC_MSG_RESULT($gccver)

    CFLAGS="$CFLAGS -Wall -W -Wstrict-prototypes -pedantic"

    dnl Define stricter policy on GNU/Linux, all symbols must be resolved
    case $target in
      *linux* | *solaris*)
        LDFLAGS="$LDFLAGS -Wl,-z,defs"
        ;;
      *os2* | *cygwin* | *mingw*)
        APP_LDFLAGS="-no-undefined"
        ;;
    esac
elif test x"$enable_ssp" != x"no"; then
    AC_MSG_NOTICE([Disabling stack-smashing protection because compiler is not GCC])
    enable_ssp=no
fi


dnl Stack protector
dnl
dnl -fenable-stack-protector and -fenable-stack-protector-all came in gcc-4.1
dnl -fenable-stack-protector-strong is available from gcc-4.9
dnl
dnl They can say --enable-stack-protector= one of yes, no, all or strong
dnl Plain --enable-stack-protector is equivalent to =yes
dnl That sets $enable_ssp to one of four options:
dnl "no" disables -fstack-protector of any kind.
dnl "yes" enables -fstack-protector or fails if it's not available.
dnl "all" or "strong" require that flag to be available in the gcc you have.
dnl "auto" chooses -fstack-protector-strong if it's available or
dnl                -fstack-protector if only that is available or
dnl                no stack protection if none is available.
dnl "auto" is the default if no --enable-stack-protector option is given.

AC_ARG_ENABLE(stack-protector,
    [AS_HELP_STRING([--disable-stack-protector|--enable-stack-protector[[=strong|all]]],
	[Disable GCC's/libc's stack-smashing protection or select the given level. With no such option it enables the best available of plain and strong])],
    [enable_ssp=$enableval],
    [enable_ssp=auto])

case "$enable_ssp" in # (( for editors' bracket-matching
    yes|no|all|strong|auto) ;;
    *) AC_MSG_ERROR([invalid value $enable_ssp for --enable-stack-protector]) ;;
esac

have_ssp=no
have_ssp_strong=no
case "$gccver" in
""|1.*) ;;	# For safety.
2|2.*)	;;
3|3.*)	;;
4|4.[[12345678]]*)	# 4.9 is the last of the 4.X series
	have_ssp=yes ;;
4.9*|[[567891234]]*)	# OK up to gcc-999 :)
	have_ssp=yes
	have_ssp_strong=yes ;;
*)	# It's not GCC or we are confused, so assume "no"
	;;
esac

dnl If they asked for protection and there is none, stop.
if test x"$enable_ssp" != x"no" && test x"$enable_ssp" != x"auto"
then
    if test x"$GCC" != x"yes"
    then
	AC_MSG_ERROR([Only GCC has stack-smashing protection and your compiler is not GCC])
    fi
    if test x"$have_ssp" = x"no"
    then
	AC_MSG_ERROR([gcc-$gccver does not have -fstack-protector])
    fi
fi

case "$enable_ssp" in
yes)
    if test x"$have_ssp" = x"yes"
    then
	CFLAGS="$CFLAGS -fstack-protector"
    else
	AC_MSG_ERROR([gcc-$gccver does not have -fstack-protector])
    fi ;;
all) # When you have -fstack-protector you also have -fstack-protector-all
    if test x"$have_ssp" = x"yes"
    then
	CFLAGS="$CFLAGS -fstack-protector-all"
    else
	AC_MSG_ERROR([gcc-$gccver does not have -fstack-protector-all])
    fi ;;
strong)
    if test x"$have_ssp_strong" = x"yes"
    then
	CFLAGS="$CFLAGS -fstack-protector-strong"
    else
	AC_MSG_ERROR([gcc-$gccver does not have -fstack-protector-strong])
    fi ;;
auto)
    if test x"$have_ssp" = x"yes"
    then
	if test x"$have_ssp_strong" = x"yes"
	then
	    CFLAGS="$CFLAGS -fstack-protector-strong"
	    enable_ssp=strong	# For the final report
	else
	    CFLAGS="$CFLAGS -fstack-protector"
	    enable_ssp=yes		# For the final report
	fi
    fi ;;
esac

AC_SUBST(APP_LDFLAGS)
AC_SUBST(WARN_CFLAGS)


AC_ARG_WITH(distro, AS_HELP_STRING([--with-distro=distro], [Provide distribution name]))
if test "x$with_distro" != "x"; then
  DISTRO="$with_distro"
  AC_SUBST(DISTRO)
  AC_DEFINE(HAVE_DISTRO, 1, [1 if DISTRO is defined])
  have_distro=yes
else
  DISTRO="not specified!"
fi
AM_CONDITIONAL(HAVE_DISTRO, test x$have_distro = xyes)

dnl Check for system dependent features.
AC_C_BIGENDIAN
AC_C_INLINE
AC_C_CONST

dnl Suggested by autoupdate
AC_PROG_EGREP

dnl Checks for header files.
AC_CHECK_HEADERS(fcntl.h unistd.h byteswap.h sys/ioctl.h sys/select.h sys/stat.h sys/time.h sys/timeb.h sys/types.h sys/utsname.h sys/wait.h termios.h glob.h fenv.h stropts.h)

dnl Checks for library functions.
AC_CHECK_FUNCS(strcasecmp strdup popen vsnprintf gettimeofday mkstemp fmemopen)
AC_CHECK_MEMBERS([struct stat.st_blocks], [], [], [[#include <sys/stat.h>]])
AC_CHECK_FUNCS(getenv setenv execvp)
AC_CHECK_FUNCS(posix_fadvise)

dnl P11: independently compiled ISA convenience libraries. Never extend global
dnl CFLAGS with ISA switches. Reject a compiler that cannot isolate AVX1
dnl without AVX2/FMA, rather than relabeling an AVX2 object as AVX1.
DSD_SSE2_CFLAGS='-msse2 -mno-avx -ffp-contract=off -fno-lto'
DSD_AVX1_CFLAGS='-mavx -mno-avx2 -mno-fma -ffp-contract=off -fno-lto'
dnl P12 baseline requires AVX2 permutations, but must NOT require FMA.
DSD_AVX2_CFLAGS='-mavx2 -mno-fma -ffp-contract=off -fno-lto'
dnl P13: AVX-512F only, not DQ/BW/VL/FMA. Compiler must prove isolation.
DSD_AVX512_CFLAGS='-mavx512f -mno-avx512dq -mno-avx512bw -mno-avx512vl -mno-fma -ffp-contract=off -fno-lto'
have_dsd_sse2=no
have_dsd_avx1=no
have_dsd_avx2=no
have_dsd_avx512=no
case "$host_cpu" in
  i?86|x86_64|amd64)
    save_p11_CFLAGS=$CFLAGS
    CFLAGS="$CFLAGS $DSD_SSE2_CFLAGS"
    AC_MSG_CHECKING([for independently compiled SSE2 DSD kernels])
    AC_COMPILE_IFELSE([AC_LANG_PROGRAM([[#include <emmintrin.h>]],
      [[__m128d d = _mm_set1_pd(1.); d = _mm_add_pd(d,d);
        volatile double out[2]; _mm_storeu_pd((double *)out,d);]])],
      [have_dsd_sse2=yes],[])
    AC_MSG_RESULT([$have_dsd_sse2])
    CFLAGS="$save_p11_CFLAGS $DSD_AVX1_CFLAGS"
    AC_MSG_CHECKING([for independently compiled AVX1 without AVX2/FMA])
    AC_COMPILE_IFELSE([AC_LANG_PROGRAM([[#include <immintrin.h>]],
      [[__m256d d = _mm256_set1_pd(1.); d = _mm256_add_pd(d,d);
        volatile double out[4]; _mm256_storeu_pd((double *)out,d);]])],
      [have_dsd_avx1=yes],[])
    AC_MSG_RESULT([$have_dsd_avx1])
    CFLAGS="$save_p11_CFLAGS $DSD_AVX2_CFLAGS"
    AC_MSG_CHECKING([for isolated non-FMA AVX2 full-width permutations])
    AC_COMPILE_IFELSE([AC_LANG_PROGRAM([[#include <immintrin.h>]],
      [[__m256d d = _mm256_set_pd(4.,3.,2.,1.);
        d = _mm256_permute4x64_pd(d,0x1b);
        volatile double out[4]; _mm256_storeu_pd((double *)out,d);]])],
      [have_dsd_avx2=yes],[])
    AC_MSG_RESULT([$have_dsd_avx2])
    CFLAGS="$save_p11_CFLAGS $DSD_AVX512_CFLAGS"
    AC_MSG_CHECKING([for isolated non-FMA AVX-512F permutations and opmask])
    AC_COMPILE_IFELSE([AC_LANG_PROGRAM([[#include <immintrin.h>]],
      [[__m512d d = _mm512_set1_pd(1.);
        __m512i v = _mm512_setr_epi64(7,6,5,4,3,2,1,0);
        d = _mm512_permutexvar_pd(v,d);
        d = _mm512_maskz_mov_pd(0x7f,d);
        volatile double out[8]; _mm512_storeu_pd((double *)out,d);]])],
      [have_dsd_avx512=yes],[])
    AC_MSG_RESULT([$have_dsd_avx512])
    dnl Clang's target feature dependency disables AVX512F with -mno-fma.
    dnl Restore AVX512F and suppress the FMA-dependent preprocessing path.
    dnl Strict FP contraction remains off; the compiled object is audited
    dnl independently for FMA and all other out-of-tier instructions.
    if test "$have_dsd_avx512" != yes; then
      dsd_clang_avx512_flags='-mno-fma -mavx512f -mno-avx512dq -mno-avx512bw -mno-avx512vl -U__FMA__ -ffp-contract=off -fno-lto'
      CFLAGS="$save_p11_CFLAGS $dsd_clang_avx512_flags"
      AC_MSG_CHECKING([for Clang AVX-512F with non-FMA source and contraction policy])
      AC_COMPILE_IFELSE([AC_LANG_PROGRAM([[#include <immintrin.h>
#if !defined(__clang__) || !defined(__AVX512F__) || defined(__FMA__)
#error incompatible target macros
#endif
]], [[__m512d d = _mm512_set1_pd(1.);
        __m512i v = _mm512_setr_epi64(7,6,5,4,3,2,1,0);
        d = _mm512_permutexvar_pd(v,d);
        d = _mm512_maskz_mov_pd(0x7f,d);
        volatile double out[8]; _mm512_storeu_pd((double *)out,d);]])],
        [have_dsd_avx512=yes; DSD_AVX512_CFLAGS=$dsd_clang_avx512_flags],[])
      AC_MSG_RESULT([$have_dsd_avx512])
    fi
    CFLAGS=$save_p11_CFLAGS
    ;;
esac
if test "$have_dsd_sse2" = yes; then
  AC_DEFINE([HAVE_DSD_SSE2], [1], [Have isolated SSE2 DSD kernels])
fi
if test "$have_dsd_avx1" = yes; then
  AC_DEFINE([HAVE_DSD_AVX1], [1], [Have isolated AVX1 DSD kernels])
fi
if test "$have_dsd_avx2" = yes; then
  AC_DEFINE([HAVE_DSD_AVX2], [1], [Have isolated non-FMA AVX2 DSD kernels])
fi
if test "$have_dsd_avx512" = yes; then
  AC_DEFINE([HAVE_DSD_AVX512], [1], [Have isolated non-FMA AVX-512F DSD kernels])
fi
AM_CONDITIONAL([HAVE_DSD_AVX512], [test "$have_dsd_avx512" = yes])
AC_SUBST([DSD_AVX512_CFLAGS])
AM_CONDITIONAL([HAVE_DSD_AVX2], [test "$have_dsd_avx2" = yes])
AC_SUBST([DSD_AVX2_CFLAGS])
AM_CONDITIONAL([HAVE_DSD_SSE2], [test "$have_dsd_sse2" = yes])
AM_CONDITIONAL([HAVE_DSD_AVX1], [test "$have_dsd_avx1" = yes])
AC_SUBST([DSD_SSE2_CFLAGS])
AC_SUBST([DSD_AVX1_CFLAGS])

dnl R16: isolate the exact x86-64 kernels and compile only the baseline
dnl reference on hosts without the required compiler/OS facilities.
AC_ARG_ENABLE([sdm12-avx512], AS_HELP_STRING([--disable-sdm12-avx512],
  [Build the SDM-12 portable reference only]), [], [enable_sdm12_avx512=yes])
AC_ARG_WITH([sdm12-tune], AS_HELP_STRING([--with-sdm12-tune=generic|znver4],
  [Schedule SDM-12 full backend for generic x86-64 or AMD Zen 4 (default generic)]),
  [], [with_sdm12_tune=generic])
AS_CASE([$with_sdm12_tune], [generic|znver4], [], [AC_MSG_ERROR([invalid SDM-12 tune])])
SDM12_TUNE_CFLAGS=""
SDM12_BASE_CFLAGS=""
SDM12_R3_CFLAGS="-mavx512f -mavx512dq -mavx512vl -mprefer-vector-width=256"
case "$host_cpu" in
  x86_64|amd64) SDM12_BASE_CFLAGS="-march=x86-64 -mtune=generic" ;;
esac
have_sdm12_full=no
case "$host_cpu:$host_os:$enable_sdm12_avx512" in
  x86_64:linux*:yes|amd64:linux*:yes)
    save_sdm12_CFLAGS=$CFLAGS
    SDM12_TUNE_CFLAGS="-mtune=$with_sdm12_tune"
    CFLAGS="$CFLAGS $SDM12_BASE_CFLAGS $SDM12_TUNE_CFLAGS -std=c11 -mavx512f -mavx512dq -mavx512vl -mfma -mpopcnt -pthread -ffp-contract=off -fno-fast-math -fexcess-precision=standard"
    AC_MSG_CHECKING([for R16 SDM-12 AVX-512 and POSIX worker support])
    AC_LINK_IFELSE([AC_LANG_PROGRAM([[
      #define _GNU_SOURCE
      #include <immintrin.h>
      #include <pthread.h>
      #include <stdatomic.h>
      #include <sched.h>
      #include <stdlib.h>
      static void *worker(void *p) { return p; }
    ]], [[
      pthread_t t; pthread_attr_t a; cpu_set_t mask;
      _Atomic unsigned n=0; void *p=aligned_alloc(64,64);
      __m512d v=_mm512_set1_pd(1.0);
      __asm__ volatile("vaddpd %0, %0, %0" : "+v"(v));
      CPU_ZERO(&mask); CPU_SET(0,&mask);
      pthread_attr_init(&a); pthread_attr_setaffinity_np(&a,sizeof mask,&mask);
      if (!pthread_create(&t,&a,worker,p)) pthread_join(t,0);
      pthread_attr_destroy(&a); free(p);
      return !__builtin_cpu_supports("avx512dq") || atomic_load(&n);
    ]])], [have_sdm12_full=yes], [])
    AC_MSG_RESULT([$have_sdm12_full])
    CFLAGS=$save_sdm12_CFLAGS
    AS_IF([test "$with_sdm12_tune" != generic && test "$have_sdm12_full" != yes],
      [AC_MSG_ERROR([requested SDM-12 tune is unavailable with this compiler])])
    dnl Clang ties AVX-512 enablement to FMA; contraction is disabled.
    AS_IF([$CC --version 2>/dev/null | grep -i clang >/dev/null], [],
      [SDM12_R3_CFLAGS="$SDM12_R3_CFLAGS -mno-fma"])
    ;;
esac
AM_CONDITIONAL([HAVE_SDM12_FULL], [test "$have_sdm12_full" = yes])
AC_SUBST([SDM12_BASE_CFLAGS])
AC_SUBST([SDM12_TUNE_CFLAGS])
AC_SUBST([SDM12_R3_CFLAGS])

dnl SDM-7 baseline dispatcher plus isolated x86 planners. Parallel R13
 dnl uses Linux affinity; other platforms retain the serial tiers.
case "$host_cpu" in
  x86_64|amd64) have_sdm7_x86=yes ;;
  *) have_sdm7_x86=no ;;
esac
case "$have_sdm7_x86:$host_os" in
  yes:linux*) have_sdm7_workers=yes ;;
  *) have_sdm7_workers=no ;;
esac
AM_CONDITIONAL([HAVE_SDM7_X86], [test "$have_sdm7_x86" = yes])
case "$host_cpu" in
  aarch64|arm64) have_sdm1024_neon=yes ;;
  *) have_sdm1024_neon=no ;;
esac
AM_CONDITIONAL([HAVE_SDM1024_NEON], [test "$have_sdm1024_neon" = yes])
AM_CONDITIONAL([HAVE_SDM7_WORKERS], [test "$have_sdm7_workers" = yes])

dnl R15 DSD512: independently probe compiler support. Clang requires the
 dnl AVX-512 options after -mno-fma; strict contraction remains disabled.
SDM512_AVX512_FLAGS="-mno-fma -mavx512f -mavx512dq -mavx512vl -mavx512vpopcntdq -mpopcnt"
have_sdm512_avx512=no
AS_IF([test "$have_sdm7_x86" = yes], [
  save_sdm512_CFLAGS=$CFLAGS
  CFLAGS="$CFLAGS $SDM12_BASE_CFLAGS $SDM512_AVX512_FLAGS -ffp-contract=off -fno-fast-math -fno-associative-math"
  AC_MSG_CHECKING([for R15 AVX-512 VPOPCNTDQ intrinsics])
  AC_LINK_IFELSE([AC_LANG_PROGRAM([[#include <immintrin.h>]], [[
    __m256i a=_mm256_set1_epi64x(7);
    __m256i b=_mm256_popcnt_epi64(a);
    return _mm256_extract_epi32(b,0)!=3 || !__builtin_cpu_supports("avx512vpopcntdq");
  ]])], [have_sdm512_avx512=yes], [])
  AC_MSG_RESULT([$have_sdm512_avx512])
  CFLAGS=$save_sdm512_CFLAGS
])
AM_CONDITIONAL([HAVE_SDM512_AVX512], [test "$have_sdm512_avx512" = yes])
AC_SUBST([SDM512_AVX512_FLAGS])

dnl aligned alloc required for sdm_x86.h using AVX (32-byte) or SSE2 (16-byte)
AC_CHECK_FUNCS(aligned_alloc memalign posix_memalign)

dnl Check if math library is needed.
AC_SEARCH_LIBS([pow], [m])
AC_SEARCH_LIBS([lrint], [m])
AC_CHECK_FUNCS([lrint])

dnl Large File Support
AC_SYS_LARGEFILE
AC_FUNC_FSEEKO
if test "$ac_cv_sys_file_offset_bits" = "64"; then
  dnl This is either a 64-bit platform or a 32-bit platform
  dnl that supports large files.
  dnl There are to many broken glibc+kernel's out there that
  dnl detect 64-bit off_t on 32-bit system and require
  dnl _LARGEFILE_SOURCE to make fseeko() go into 64-bit mode.
  dnl Force defining _LARGEFILE_SOURCE always.  My assumption
  dnl is its harmlessly ignored on 64-bit platforms and platforms
  dnl that chose other solutions.
  AC_MSG_NOTICE(Forcing _LARGEFILE_SOURCE to be safe since off_t is 64 bits)
  AC_DEFINE(_LARGEFILE_SOURCE, 1)
fi

dnl Allow libtool to be silenced
AC_MSG_CHECKING([whether libtool should be silenced])
AC_ARG_ENABLE(silent-libtool,
    AS_HELP_STRING([--disable-silent-libtool], [Verbose libtool]),,enable_silent_libtool=yes)
AC_MSG_RESULT($enable_silent_libtool)
if test "$enable_silent_libtool" = "yes"; then
    LIBTOOLFLAGS=--silent
fi
AC_SUBST(LIBTOOLFLAGS)

dnl Check if ltdl should be enabled.
using_win32_ltdl="no"
if test "$using_libltdl" != "no"; then
  case $target in
    *mingw*)
    AC_DEFINE([HAVE_WIN32_LTDL_H], 1, [Define to 1 to use internal win32 ltdl])
    LIBLTDL=""
    using_win32_ltdl="yes"
    ;;
    *)
     AC_CHECK_HEADERS(ltdl.h,
		     AC_CHECK_LIB(ltdl, lt_dlinit, LIBLTDL="$LIBLTDL -lltdl",
				  using_libltdl=no), using_libltdl=no)
    ;;
  esac
fi
if test "$using_libltdl" = yes; then
  AC_DEFINE([HAVE_LIBLTDL], 1, [Define to 1 if you have libltdl])
fi
AM_CONDITIONAL(HAVE_LIBLTDL, test x$using_libltdl = xyes && test x$using_win32_ltdl = xno)
AM_CONDITIONAL(HAVE_WIN32_LTDL, test x$using_win32_ltdl = xyes)
AC_SUBST(LIBLTDL)


dnl Check for OpenMP
AC_OPENMP
if test "x$OPENMP_CFLAGS" != "x"; then  dnl Old libtool workaround start
  AC_MSG_CHECKING([for libtool version])
  lt_version="$(grep '^VERSION' $srcdir/ltmain.sh | sed -e 's/VERSION\=//g;s/ .*//g;s/"//g')"
  AS_VERSION_COMPARE([$lt_version], [2.4],
    [AS_IF([test "$GCC" = "yes"],
       [AC_MSG_RESULT([$lt_version, needs OpenMP linker workaround])
        GOMP_LIBS="-lgomp"],
       [AC_MSG_RESULT([$lt_version and not GCC, deactivating OpenMP])
        OPENMP_CFLAGS=""])],
    [AC_MSG_RESULT([$lt_version, OK])],
    [AC_MSG_RESULT([$lt_version, OK])])
fi
AC_SUBST(GOMP_LIBS)  dnl Old libtool workaround end.
                     dnl Only necessary if libtool version < 2.4, as older
                     dnl versions don't pass on "-fopenmp" to the linker.
                     dnl One day, replace with LT_PREREQ([2.4]) above.
CFLAGS="$CFLAGS $OPENMP_CFLAGS"


dnl Check for magic library
AC_ARG_WITH(magic,
    AS_HELP_STRING([--without-magic],
        [Don't try to use magic]))
using_magic=no
if test "$with_magic" != "no"; then
    using_magic=yes
    AC_CHECK_HEADER(magic.h,
        [AC_CHECK_LIB(magic, magic_open, MAGIC_LIBS="-lmagic",using_magic=no)],
        using_magic=no)
    if test "$with_magic" = "yes" && test "$using_magic" = "no"; then
        AC_MSG_FAILURE([cannot find magic])
    fi
fi
if test "$using_magic" = yes; then
   AC_DEFINE(HAVE_MAGIC, 1, [Define to 1 if you have magic.])
fi
AM_CONDITIONAL(HAVE_MAGIC, test x$using_magic = xyes)
AC_SUBST(MAGIC_LIBS)



dnl Check for png libraries
AC_ARG_WITH(png,
    AS_HELP_STRING([--without-png],
        [Don't try to use png]))
using_png=no
if test "$with_png" != "no"; then
    AC_CHECK_HEADERS(png.h libpng/png.h,using_png=yes)
    if test "$using_png" = "yes"; then
        AC_CHECK_LIB(png, png_set_rows, PNG_LIBS="$PNG_LIBS -lpng -lz", 
		     [AC_CHECK_LIB(png12, png_set_rows, 
		      PNG_LIBS="$PNG_LIBS -lpng12 -lz", 
		      using_png=no, -lz)], -lz)
    fi
    if test "$with_png" = "yes" && test "$using_png" = "no"; then
        AC_MSG_FAILURE([cannot find png])
    fi
fi
if test "$using_png" = yes; then
   AC_DEFINE(HAVE_PNG, 1, [Define to 1 if you have PNG.])
fi
AM_CONDITIONAL(HAVE_PNG, test x$using_png = xyes)
AC_SUBST(PNG_LIBS)



dnl Check for FFTW3 libraries
AC_ARG_WITH(fftw,
    AS_HELP_STRING([--without-fftw],
        [Don't try to use FFTW]))
using_fftw=no
AS_IF([test "x$with_fftw" != xno], [
    AC_CHECK_HEADERS([fftw3.h], [using_fftw=yes])
    AS_IF([test "x$using_fftw" = xyes],
        [ AC_CHECK_LIB([fftw3], [fftw_execute],
			[FFTW_LIBS="$FFTW_LIBS -lfftw3"], [using_fftw=no]) ])

    AS_IF([test "x$with_fftw" = xyes && test "x$using_fftw" = xno],
        [ AC_MSG_FAILURE([cannot find FFTW3]) ])
])
AS_IF([test "x$using_fftw" = xyes],
   [ AC_DEFINE(HAVE_FFTW, 1, [Define to 1 if you have FFTW3.]) ])
AM_CONDITIONAL(HAVE_FFTW, test x"$using_fftw" = xyes)
AC_SUBST(FFTW_LIBS)



dnl Check for speexdsp libraries
AC_ARG_WITH(speexdsp,
    AS_HELP_STRING([--without-speexdsp],
        [Don't try to use libspeexdsp]))
using_speexdsp=no
if test "x$with_speexdsp" != xno; then
    using_speexdsp=yes
    AC_CHECK_HEADERS(speex/speex_types.h speex/speex_preprocess.h,
	[using_speexdsp=yes])
    AC_MSG_CHECKING([whether to dlopen speexdsp])
    AC_ARG_ENABLE(dl_speexdsp,
      AS_HELP_STRING([--enable-dl-speexdsp], [Dlopen speexdsp instead of linking in.]),
      enable_dl_speexdsp=$enableval, enable_dl_speexdsp=no)
    AC_MSG_RESULT($enable_dl_speexdsp)
    if test "x$using_libltdl" = "xyes" && test "x$enable_dl_speexdsp" = "xyes"; then
      AC_DEFINE(DL_SPEEXDSP, 1, [Define to dlopen() speexdsp.])
    else
      enable_dl_speexdsp=no
      AC_CHECK_LIB(speexdsp, speex_preprocess_run, SPEEXDSP_LIBS="$SPEEXDSP_LIBS -lspeexdsp", using_speexdsp=no)
      if test "x$using_speexdsp" = "xyes"; then
        AC_DEFINE(HAVE_SPEEXDSP, 1, [Define if the speexdsp library was found.])
      fi
      if test "x$with_speexdsp" = "xyes" && test "x$using_speexdsp" = "xno"; then
        AC_MSG_FAILURE([cannot find libspeexdsp])
      fi
    fi
fi
AS_IF([test "x$using_speexdsp" = xyes],
   [ AC_DEFINE(HAVE_SPEEXDSP, 1, [Define to 1 if you have libspeexdsp.]) ])
AM_CONDITIONAL(HAVE_SPEEXDSP, test x"$using_speexdsp" = xyes)
AC_SUBST(SPEEXDSP_LIBS)



dnl Test for LADSPA
AC_ARG_WITH(ladspa,
    AS_HELP_STRING([--without-ladspa], [Don't try to use LADSPA]))
using_ladspa=no
if test "$with_ladspa" != "no" && test "$using_libltdl" = "yes"; then
    using_ladspa=yes
    AC_DEFINE(HAVE_LADSPA_H, 1, [1 if should enable LADSPA])
fi
LADSPA_PATH=${libdir}/ladspa
AC_ARG_WITH(ladspa-path,
    AS_HELP_STRING([--with-ladspa-path], [Default search path for LADSPA plugins]))
AC_SUBST(LADSPA_PATH)



dnl Prefer curl to wget?
AC_ARG_WITH(curl,
    AS_HELP_STRING([--with-curl], [prefer curl to wget]))
using_curl=no
if test "$with_curl" = "yes"; then
    using_curl=yes
    AC_DEFINE(USING_CURL, 1, [1 if we should try curl before wget])
fi


dnl Test for using ffmpeg
AC_ARG_WITH(ffmpeg,
    AS_HELP_STRING([--with-ffmpeg], [Use ffmpeg to decode otherwise unsupported formats]))
using_ffmpeg=no
if test "$with_ffmpeg" != "no"; then
    # We've already checked for popen() but AC_CHECK_FUNCS() doesn't leave
    # anything that we can use here, so check again.
    AC_CHECK_FUNC(popen,
	[using_ffmpeg=yes
	 AC_DEFINE(USING_FFMPEG, 1, [1 if should use ffmpeg to decode otherwise unsupported formats])],
	[AS_IF([test x"$with_ffmpeg" = x"yes"],
	  [AC_MSG_FAILURE([--with-ffmpeg requires the presence of popen()])],
	  [AC_MSG_NOTICE([ffmpeg requires the presence of popen(); compiling without])])])
    if test "$using_ffmpeg" = yes
    then
      # ffmpeg.c can use these to improve autodetection when stdin is a pipe
      dnl pipe/fork probes are shared with the URL process runner below.
      AC_CHECK_FUNCS(pipe fork)
    fi
fi



dnl Custom fork/exec pipes require a mutex-protected PID/FILE* registry.
dnl Some systems need -lpthread; pthread symbols are in libc on others.
AS_IF([test "x$ac_cv_func_pipe" = xyes && test "x$ac_cv_func_fork" = xyes], [
  AC_CHECK_HEADERS([pthread.h], [],
                   [AC_MSG_FAILURE([fork pipes require pthread.h])])
  AC_SEARCH_LIBS([pthread_mutex_lock], [pthread], [],
                 [AC_MSG_FAILURE([fork pipes require POSIX thread mutexes])])
])

dnl Check for MP3-reading libraries

dnl Check for MAD libraries
AC_ARG_WITH(mad,
    AS_HELP_STRING([--without-mad],
        [Don't try to use MAD (MP3 Audio Decoder)]))
using_mad=no
if test "x$with_mad" != "xno"; then
    using_mad=yes
    AC_MSG_CHECKING([whether to dlopen mad])
    AC_ARG_ENABLE(dl_mad,
      AS_HELP_STRING([--enable-dl-mad], [Dlopen mad instead of linking in.]),
      enable_dl_mad=$enableval, enable_dl_mad=no)
    AC_MSG_RESULT($enable_dl_mad)
    if test "x$using_libltdl" = "xyes" && test "x$enable_dl_mad" = "xyes"; then
      AC_DEFINE(DL_MAD, 1, [Define to dlopen() mad.])
    else
      enable_dl_mad=no
      AC_CHECK_HEADERS(mad.h,, using_mad=no)
      AC_CHECK_LIB(mad, mad_stream_buffer, MP3_LIBS="$MP3_LIBS -lmad", using_mad=no)
    fi
    if test "x$using_mad" = "xyes"; then
      AC_DEFINE(HAVE_MAD, 1, [Define if the MAD library was found.])
    fi
    if test "x$with_mad" = "xyes" && test "x$using_mad" = "xno"; then
      AC_MSG_FAILURE([cannot find libmad])
    fi
fi



dnl Check for id3tag libraries
AC_ARG_WITH(id3tag,
    AS_HELP_STRING([--without-id3tag],
        [Don't try to use id3tag]))
using_id3tag=no
if test "$with_id3tag" != "no"; then
    using_id3tag=yes
    AC_CHECK_HEADER(id3tag.h,
        [AC_CHECK_LIB(id3tag, id3_file_open, ID3_LIBS="-lid3tag -lz", using_id3tag=no, -lz)],
        using_id3tag=no)
    if test "$with_id3tag" = "yes" && test "$using_id3tag" = "no"; then
        AC_MSG_FAILURE([cannot find id3tag])
    fi
fi
if test "$using_id3tag" = yes; then
   AC_DEFINE(HAVE_ID3TAG, 1, [Define to 1 if you have id3tag.])
fi
AM_CONDITIONAL(HAVE_ID3TAG, test x$using_id3tag = xyes)
AC_SUBST(ID3_LIBS)



dnl Check for LAME library.
AC_ARG_WITH(lame,
    AS_HELP_STRING([--without-lame],
        [Don't try to use LAME (LAME Ain't an MP3 Encoder)]))
using_lame=no
if test "$with_lame" != "no"; then
    using_lame=yes
    AC_MSG_CHECKING([whether to dlopen lame])
    AC_ARG_ENABLE(dl_lame,
      AS_HELP_STRING([--enable-dl-lame], [Dlopen lame instead of linking in.]),
      enable_dl_lame=$enableval, enable_dl_lame=no)
    AC_MSG_RESULT($enable_dl_lame)
    if test "x$using_libltdl" = "xyes" && test "x$enable_dl_lame" = "xyes"; then
      AC_DEFINE(DL_LAME, 1, [Define to dlopen() lame.])
    else
      enable_dl_lame=no
      AC_CHECK_HEADERS(lame/lame.h, [],
        [AC_CHECK_HEADERS(lame.h, [], using_lame=no)])
      AC_CHECK_LIB(mp3lame, lame_get_lametag_frame, MP3_LIBS="$MP3_LIBS -lmp3lame", using_lame=no)
    fi
    if test "x$using_lame" = "xyes"; then
      AC_DEFINE(HAVE_LAME, 1, [Define to 1 if the lame library was found.])
    fi
    # See if it includes ID3tag support
    AC_CHECK_LIB(mp3lame, id3tag_set_fieldvalue)
    if test "x$ac_cv_lib_mp3lame_id3tag_set_fieldvalue" = "xyes"; then
      AC_DEFINE(HAVE_LAME_ID3TAG, 1, [Define to 1 if lame supports optional ID3 tags.])
    fi
    if test "x$with_lame" = "xyes" && test "x$using_lame" = "xno"; then
      AC_MSG_FAILURE([cannot find LAME])
    fi
fi



dnl Check for Twolame library
AC_ARG_WITH(twolame,
    AS_HELP_STRING([--without-twolame],
        [Don't try to use Twolame (MP2 Audio Encoder)]))
using_twolame=no
if test "x$with_twolame" != "xno"; then
    using_twolame=yes
    AC_MSG_CHECKING([whether to dlopen twolame])
    AC_ARG_ENABLE(dl_twolame,
      AS_HELP_STRING([--enable-dl-twolame], [Dlopen twolame instead of linking in.]),
      enable_dl_twolame=$enableval, enable_dl_twolame=no)
    AC_MSG_RESULT($enable_dl_twolame)
    if test "x$using_libltdl" = "xyes" && test "x$enable_dl_twolame" = "xyes"; then
      AC_DEFINE(DL_TWOLAME, 1, [Define to dlopen() libtwolame.])
    else
      enable_dl_twolame=no
      AC_CHECK_HEADERS(twolame.h,, using_twolame=no)
      AC_CHECK_LIB(twolame, twolame_init, MP3_LIBS="$MP3_LIBS -ltwolame",using_twolame=no)
    fi
    if test "x$using_twolame" = "xyes"; then
      AC_DEFINE(HAVE_TWOLAME, 1, [Define to 1 if the lame library was found.])
    fi
    if test "x$with_twolame" = "xyes" && test "x$using_twolame" = "xno"; then
      AC_MSG_FAILURE([cannot find libtwolame])
    fi
fi



# Check for libdolbyb
AC_ARG_WITH(dolbyb,
    AS_HELP_STRING([--without-dolbyb],
        [Don't try to use libdolbyb]))
if test "x$with_dolbyb" != xno
then
    AC_CHECK_HEADERS(dolbyb.h,
        [AC_CHECK_LIB(dolbyb, dolbyb_restart, found_libdolbyb=yes; DOLBYB_LIBS="$DOLBYB_LIBS -ldolbyb", found_libdolbyb=no)])
    if test "x$found_libdolbyb" = xyes; then
	AC_DEFINE(EXTERNAL_DOLBYB, 1, [Define if you are using an external dolbyb library])
    else
	LIBDOLBYB_LIBADD=../libdolbyb/libdolbyb.la
        AC_DEFINE(HAVE_DOLBYB_H, 1, [Define if including dolbyb support])
    fi
    AM_CONDITIONAL(EXTERNAL_DOLBYB, test x$found_libdolbyb = xyes)
    AC_SUBST(LIBDOLBYB_LIBADD)
    AC_SUBST(DOLBYB_LIBS)
    using_dolbyb=yes
else
    # Don't compile libdolbyb but do distribute its sources
    AM_CONDITIONAL(EXTERNAL_DOLBYB, true)
    using_dolbyb=no
fi



# Check for libebur128
AC_ARG_WITH(ebur128,
    AS_HELP_STRING([--without-ebur128], [Don't try to use libebur128]))
if test "x$with_ebur128" != xno
then
    AC_CHECK_HEADERS(ebur128.h,
        [AC_CHECK_LIB(ebur128, ebur128_init, found_elibbur128=yes; EBUR128_LIBS="$EBUR128_LIBS -lebur128", found_elibbur128=no)])
    if test "x$found_elibbur128" = xyes; then
        AC_DEFINE(EXTERNAL_EBUR128, 1, [Define if you are using an external ebur128 library])
    else
      LIBEBUR128_LIBADD=../libebur128/libebur128.la
      AC_DEFINE(HAVE_EBUR128_H, 1, [Define if including ebur128 support])
    fi
    AM_CONDITIONAL(EXTERNAL_EBUR128, test "x$found_libebur128" = xyes)
    AC_SUBST(LIBEBUR128_LIBADD)
    AC_SUBST(EBUR128_LIBS)
    using_ebur128=yes
else
    # Don't compile libebur128 but do distribute its sources
    AM_CONDITIONAL(EXTERNAL_EBUR128, true)
    using_ebur128=no
fi


# Check for libgsm
found_libgsm=yes
AC_CHECK_HEADERS(gsm/gsm.h, ,
    [AC_CHECK_HEADERS(gsm.h, ,found_libgsm=no)])
    AC_CHECK_LIB(gsm, gsm_create, GSM_LIBS="$GSM_LIBS -lgsm", found_libgsm=no)
if test "$found_libgsm" = yes; then
    AC_DEFINE(EXTERNAL_GSM, 1, [Define if you are using an external GSM library])
else
    LIBGSM_LIBADD=../libgsm/libgsm.la
fi
AM_CONDITIONAL(EXTERNAL_GSM, test x$found_libgsm = xyes)
AC_SUBST(LIBGSM_LIBADD)



# Check for liblpc10
found_liblpc10=yes
AC_CHECK_HEADERS(lpc10.h, ,
    [AC_CHECK_HEADERS(lpc10.h, ,found_liblpc10=no)])
    AC_CHECK_LIB(lpc10, create_lpc10_encoder_state, LPC10_LIBS="$LPC10_LIBS -llpc10", found_liblpc10=no)
if test "$found_liblpc10" = yes; then
    AC_DEFINE(EXTERNAL_LPC10, 1, [Define if you are using an external LPC10 library])
else
    LIBLPC10_LIBADD=../lpc10/liblpc10.la
fi
AM_CONDITIONAL(EXTERNAL_LPC10, test x$found_liblpc10 = xyes)
AC_SUBST(LIBLPC10_LIBADD)



# Check for Ogg Vorbis
AC_OPTIONAL_FORMAT(oggvorbis, OGG_VORBIS, [AC_CHECK_HEADER(vorbis/codec.h,
  [AC_CHECK_LIB(ogg, ogg_packet_clear, OGG_VORBIS_LIBS="$OGG_VORBIS_LIBS -logg", using_oggvorbis=no)
  AC_CHECK_LIB(vorbis, vorbis_analysis_headerout, OGG_VORBIS_LIBS="-lvorbis $OGG_VORBIS_LIBS", using_oggvorbis=no, $OGG_VORBIS_LIBS)
  AC_CHECK_LIB(vorbisfile, ov_clear, OGG_VORBIS_LIBS="-lvorbisfile $OGG_VORBIS_LIBS", using_oggvorbis=no, $OGG_VORBIS_LIBS)
  AC_CHECK_LIB(vorbisenc, vorbis_encode_init_vbr, OGG_VORBIS_LIBS="-lvorbisenc $OGG_VORBIS_LIBS", using_oggvorbis=no, $OGG_VORBIS_LIBS)],
  using_oggvorbis=no)])


# Check for Opus

# We need libopusfile and libopusfile needs libopus but unfortunately
# there is a bug in opusfile.h which does
#  #include <opus_multistream.h>
# instead of what it should do, which is
#  #include "opus_multistream.h"
# or
#  #include <opus/opus_multistream.h>
# because it is next to opusfile.h in $prefix/include/opus/
# They currently refuse to fix it
# https://gitlab.xiph.org/xiph/opusfile/-/issues/2335
# so we have to work round it by changing all -I dirs to */opus
# before checking opusfile.

# Extra square brackets are required otherwise m4 mangles them
# Apply the workaround only during an actual Opus probe. A disabled or
# unavailable optional codec must not inject host include paths into
# otherwise hermetic builds.
opus_saved_CFLAGS=$CFLAGS

AC_OPTIONAL_FORMAT(opus, OPUS, [CFLAGS="$(echo "$CFLAGS" | sed 's|\(-I[[^ ]]*\)|\1 \1/opus|g') -I/usr/local/include/opus -I/usr/include/opus"
  AC_CHECK_HEADER(opus/opusfile.h,
  [AC_CHECK_LIB(opus, opus_decoder_create, OPUS_LIBS="$OPUS_LIBS -lopus", using_opus=no)
   AC_CHECK_LIB(opusfile, op_open_callbacks, OPUS_LIBS="$OPUS_LIBS -lopusfile", using_opus=no, $OPUS_LIBS $OGG_VORBIS_LIBS)
   AC_CHECK_LIB(opusenc, opus_encoder_create,
                OPUS_LIBS="$OPUS_LIBS -lopusenc"
                AC_DEFINE([HAVE_OPUSENC], 1, [Define to 1 to use libopusenc]),
                using_opusenc=no, $OPUS_LIBS $OGG_VORBIS_LIBS)
  ],
  using_opus=no)])

if test "$using_opus" = no; then
  CFLAGS=$opus_saved_CFLAGS
fi

# Check for FLAC libraries
#  Note passing in OGG_VORBIS_LIBS.  That is because FLAC has optional
#  support for OGG and if OGG libraries are found on this
#  system then its highly likely to be compiled into FLAC
#  and will require these at link time.
case $target in
  *mingw*)
  FLAC_LIBS="-lwsock32"
  ;;
esac
AC_OPTIONAL_FORMAT(flac, FLAC, [AC_CHECK_HEADER(FLAC/all.h, [AC_CHECK_DECL(FLAC_API_VERSION_CURRENT, [AC_CHECK_LIB(FLAC, FLAC__stream_encoder_new, FLAC_LIBS="-lFLAC $FLAC_LIBS $OGG_VORBIS_LIBS",using_flac=no, $FLAC_LIBS $OGG_VORBIS_LIBS)], using_flac=no, [#include <FLAC/all.h>])], using_flac=no)], using_flac=no)


ac_sox_save_AMRWB_LIBS="$AMRWB_LIBS"
tmp_using_amrwb=$opt_default
AC_CHECK_HEADERS(opencore-amrwb/dec_if.h,
		 [AC_CHECK_LIB(opencore-amrwb, D_IF_init, 
		  AMRWB_LIBS="$AMRWB_LIBS -lopencore-amrwb", tmp_using_amrwb=no)],
		  [AC_CHECK_HEADERS(amrwb/dec.h, 
		   [AC_CHECK_LIB(amrwb, D_IF_init, 
		    AMRWB_LIBS="$AMRWB_LIBS -lamrwb",tmp_using_amrwb=no)], 
		    tmp_using_amrwb=no)])
AC_ARG_ENABLE(dl_amrwb,
	      AS_HELP_STRING([--enable-dl-amrwb], 
			     [Dlopen amrbw instead of linking in.]),
			     enable_dl_amrwb=$enableval, enable_dl_amrwb=no)
if test "x$using_libltdl" = "xyes" && test "x$enable_dl_amrwb" = "xyes"; then
  AC_DEFINE(DL_AMRWB, 1, [Define to dlopen() amrwb.]) 
  dnl When enable_dl_amrwb, do not let SOX_PATH_AMRWB add libraries
  dnl to be linked in (since they will be dlopen()'ed instead).
  AMRWB_LIBS="$ac_sox_save_AMRWB_LIBS"
  dnl Force to using regardless if headers or libraries were found.
  tmp_using_amrwb=yes
else
  enable_dl_amrwb="no"
fi
AC_OPTIONAL_FORMAT(amrwb, AMRWB, [if test "x$tmp_using_amrwb" = "xno"; then using_amrwb=no; fi])

ac_sox_save_AMRNB_LIBS="$AMRNB_LIBS"
tmp_using_amrnb=$opt_default
AC_CHECK_HEADERS(opencore-amrnb/interf_dec.h, 
		 [AC_CHECK_LIB(opencore-amrnb, Decoder_Interface_init, 
		  AMRNB_LIBS="$AMRNB_LIBS -lopencore-amrnb", tmp_using_amrnb=no)],
		  [AC_CHECK_HEADER(amrnb/sp_dec.h, 
		   [AC_CHECK_LIB(amrnb, Decoder_Interface_init, 
		    AMRNB_LIBS="$AMRNB_LIBS -lamrnb", tmp_using_amrnb=no)], 
		    tmp_using_amrnb=no)])
AC_ARG_ENABLE(dl_amrnb,
	      AS_HELP_STRING([--enable-dl-amrnb], 
			     [Dlopen amrnb instead of linking in.]),
			     enable_dl_amrnb=$enableval, enable_dl_amrnb=no)
if test "x$using_libltdl" = "xyes" && test "x$enable_dl_amrnb" = "xyes"; then
  AC_DEFINE(DL_AMRNB, 1, [Define to dlopen() amrnb.]) 
  dnl When enable_dl_amrnb, do not let SOX_PATH_AMRNB add libraries
  dnl to be linked in (since they will be dlopen()'ed instead).
  AMRNB_LIBS="$ac_sox_save_AMRNB_LIBS"
  dnl Force to using regardless if headers or libraries were found.
  tmp_using_amrnb=yes
else
  enable_dl_amrnb="no"
fi
AC_OPTIONAL_FORMAT(amrnb, AMRNB, [if test "x$tmp_using_amrnb" = "xno"; then using_amrnb=no; fi])


AC_OPTIONAL_FORMAT(wavpack, WAVPACK, [AC_CHECK_HEADER(wavpack/wavpack.h, [AC_CHECK_LIB(wavpack, WavpackGetSampleRate, WAVPACK_LIBS="$WAVPACK_LIBS -lwavpack",using_wavpack=no)], using_wavpack=no)])
if test "$using_wavpack" = yes; then
  AC_CHECK_LIB(wavpack, WavpackOpenFileInputEx64, [AC_DEFINE([HAVE_LIBWAVPACK5], 1, [Define if libwavpack >= 5.0])])
fi


AC_OPTIONAL_FORMAT(sndio, SNDIO, [AC_CHECK_HEADER(sndio.h, [AC_CHECK_LIB(sndio, sio_open, SNDIO_LIBS="$SNDIO_LIBS -lsndio",using_sndio=no)], using_sndio=no)])



AC_OPTIONAL_FORMAT(coreaudio, COREAUDIO, [AC_CHECK_HEADER(CoreAudio/CoreAudio.h, [COREAUDIO_LIBS="$COREAUDIO_LIBS -Wl,-framework,CoreAudio"], using_coreaudio=no)])



AC_OPTIONAL_FORMAT(alsa, ALSA, [AC_CHECK_HEADER(alsa/asoundlib.h, [AC_CHECK_LIB(asound, snd_pcm_open, ALSA_LIBS="$ALSA_LIBS -lasound",using_alsa=no)], using_alsa=no)])



AC_OPTIONAL_FORMAT(ao, AO, [AC_CHECK_HEADER(ao/ao.h, [AC_CHECK_LIB(ao, ao_play, AO_LIBS="$AO_LIBS -lao",using_ao=no)], using_ao=no)])



AC_OPTIONAL_FORMAT(pulseaudio, PULSEAUDIO, [AC_CHECK_HEADER(pulse/simple.h, [AC_CHECK_LIB(pulse, pa_simple_new, PULSEAUDIO_LIBS="$PULSEAUDIO_LIBS -lpulse -lpulse-simple",using_pulseaudio=no,"-lpulse-simple")], using_pulseaudio=no)])


AC_OPTIONAL_FORMAT(waveaudio, WAVEAUDIO, [AC_CHECK_HEADER(mmsystem.h, [WAVEAUDIO_LIBS="$WAVEAUDIO_LIBS -lwinmm"], using_waveaudio=no, [[#include <windows.h>]])])

ac_sox_save_SNDFILE_LIBS="$SNDFILE_LIBS"
SOX_PATH_SNDFILE(tmp_using_sndfile=$opt_default, tmp_using_sndfile=no)
AC_ARG_ENABLE(dl_sndfile,
	      AS_HELP_STRING([--enable-dl-sndfile], 
			     [Dlopen sndfile instead of linking in.]),
			     enable_dl_sndfile=$enableval, enable_dl_sndfile=no)
if test "x$tmp_using_sndfile" = "xyes"; then
  if test "x$using_libltdl" = "xyes" && test "x$enable_dl_sndfile" = "xyes"; then
    AC_DEFINE(DL_SNDFILE, 1, [Define to dlopen() sndfile.]) 
    dnl When enable_dl_sndfile, do not let SOX_PATH_SNDFILE add libraries
    dnl to be linked in (since they will be dlopen()'ed instead).
    SNDFILE_LIBS="$ac_sox_save_SNDFILE_LIBS"
  else
    enable_dl_sndfile="no"
  fi
fi
AC_OPTIONAL_FORMAT(sndfile, SNDFILE, [if test "x$tmp_using_sndfile" = "xno"; then using_sndfile=no; fi])



AC_OPTIONAL_FORMAT(oss, OSS, [AC_CHECK_HEADERS(sys/soundcard.h,
	  [AC_CHECK_LIB(ossaudio, _oss_ioctl, OSS_LIBS="$OSS_LIBS -lossaudio")],
      [AC_CHECK_HEADERS(machine/soundcard.h,
	  [AC_CHECK_LIB(ossaudio, _oss_ioctl, OSS_LIBS="$OSS_LIBS -lossaudio")],
	  using_oss=no)])])
dnl AC_SUBST(OSS_LIBS)



# There is a <sys/audioio.h> on OpenBSD that doesn't define AUDIO_GETINFO
# and a load of other things SoX uses.
AC_OPTIONAL_FORMAT(sunaudio, SUN_AUDIO,
                   [AC_CHECK_HEADERS(sys/audioio.h,
                     [AC_CHECK_DECL(AUDIO_GETINFO,[],using_sunaudio=no,
                       [#include <sys/audioio.h>])],
                     [AC_CHECK_HEADERS(sun/audioio.h,, using_sunaudio=no)])])



# MP2/MP3 format depends on libmad || LAME || twolame
AC_OPTIONAL_FORMAT(mp3, MP3, [
  if test "$using_mad" != yes && test "$using_lame" != yes -a "$using_twolame" != yes; then
    using_mp3=no
  fi])



# GSM format depends on libgsm
# No need to check; GSM is always found
AC_OPTIONAL_FORMAT(gsm, GSM)



# LPC10 format depends on liblpc10
# No need to check; LPC10 is always found
AC_OPTIONAL_FORMAT(lpc10, LPC10)



dnl The primary executable is sox; aliases dispatch play/rec/soxi modes.
dnl Legacy _ng alias names remain for compatibility when symlinks are enabled.
AC_MSG_CHECKING([whether to enable symlinks])
AC_ARG_ENABLE(symlinks,
    AS_HELP_STRING([--disable-symlinks], [Do not create play, rec, soxi or legacy _ng aliases.]),,enable_symlinks=yes)
AC_MSG_RESULT($enable_symlinks)

enable_playrec_symlinks=no
if test "$enable_symlinks" = "yes"; then
  SYMLINKS=yes
  if test false \
      -o "$enable_alsa" = yes \
      -o "$enable_ao" = yes \
      -o "$enable_coreaudio" = yes \
      -o "$enable_oss" = yes \
      -o "$enable_pulseaudio" = yes \
      -o "$enable_sndio" = yes \
    ; then
    PLAYRECLINKS=yes
    enable_playrec_symlinks=yes
  fi
fi
AC_SUBST(SYMLINKS)
AC_SUBST(PLAYRECLINKS)

dnl --enable-replace now only adds optional legacy/unversioned library,
dnl header, pkg-config and library manual aliases.  sox is always the binary.
AC_MSG_CHECKING([whether to install library compatibility aliases])
AC_ARG_ENABLE(replace,
    AS_HELP_STRING([--enable-replace], [Add unversioned library/header/pkg-config/manual aliases.]),enable_replace=yes,enable_replace=no)
AC_MSG_RESULT($enable_replace)

if test "$enable_replace" = "yes"; then
  REPLACE=yes
fi
AC_SUBST(REPLACE)

AM_CONDITIONAL(STATIC_LIBSOX_ONLY, test "$enable_shared" = "no" && test "$enable_static" = "yes")

dnl Generate output files.
AC_CONFIG_FILES(Makefile src/Makefile libdolbyb/Makefile libebur128/Makefile libgsm/Makefile lpc10/Makefile test/Makefile sox_ng.pc)
AC_OUTPUT

if test "$using_dolbyb" != "no"; then
  if test "$found_libdolbyb" = "yes"; then
    dolbyb_option="(external)"
  else
    dolbyb_option="(in-tree)"
  fi
fi

if test "$using_ebur128" != "no"; then
  if test "$found_libebur128" = "yes"; then
    ebur128_option="(external)"
  else
    ebur128_option="(in-tree)"
  fi
fi

if test "$using_gsm" != "no"; then
  if test "$found_libgsm" = "yes"; then
    gsm_option="(external)"
  else
    gsm_option="(in-tree)"
  fi
fi

if test "$using_lpc10" != "no"; then
  if test "$found_liblpc10" = "yes"; then
    lpc10_option="(external)"
  else
    lpc10_option="(in-tree)"
  fi
fi

if test "$using_pkgconfig" = "no"; then
  pkgconfig_option="disabled"
else
  pkgconfig_option="$with_pkgconfigdir"
fi

# Report configuration.
echo
echo "BUILD OPTIONS"
echo "Native binary64 DSP build...$enable_native_f64 (runtime environment is checked separately)"
echo "Debugging build............$enable_debug"
echo "Distro name ...............$DISTRO"
echo "Dynamic loading support....$using_libltdl"
echo "Pkg-config location........$pkgconfig_option"
echo "Stack smashing protection..$enable_ssp"
echo "Play and rec symlinks......$enable_playrec_symlinks"
echo "Symlinks enabled...........$enable_symlinks"
echo "Replace sox................$enable_replace"
echo
echo "OPTIONAL DEVICE DRIVERS"
echo "ao (Xiph)..................$using_ao"
echo "alsa (Linux)...............$using_alsa"
echo "coreaudio (Mac OS X).......$using_coreaudio"
echo "sndio (OpenBSD)............$using_sndio"
echo "oss........................$using_oss"
echo "pulseaudio.................$using_pulseaudio"
echo "sunaudio...................$using_sunaudio"
echo "waveaudio (MS-Windows).....$using_waveaudio"
echo
echo "OPTIONAL FILE FORMATS"
echo "amrnb......................$using_amrnb"
if test "x$using_amrnb" = "xyes"; then
echo " dlopen amrnb..............$enable_dl_amrnb"
fi
echo "amrwb......................$using_amrwb"
if test "x$using_amrwb" = "xyes"; then
echo " dlopen amrwb..............$enable_dl_amrwb"
fi
echo "flac.......................$using_flac"
echo "gsm........................$using_gsm $gsm_option"
echo "lpc10......................$using_lpc10 $lpc10_option"
echo "mp1/mp2/mp3................$using_mp3"
echo " id3tag....................$using_id3tag"
echo " lame......................$using_lame"
if test "x$using_lame" = "xyes"; then
if test "x$enable_dl_lame" != "xyes"; then
echo " lame id3tag...............$ac_cv_lib_mp3lame_id3tag_set_fieldvalue"
fi
echo " dlopen lame...............$enable_dl_lame"
fi
echo " mad.......................$using_mad"
if test "x$using_mad" = "xyes"; then
echo " dlopen mad................$enable_dl_mad"
fi
echo " twolame...................$using_twolame"
if test "x$using_twolame" = "xyes"; then
echo " dlopen twolame............$enable_dl_twolame"
fi
echo "oggvorbis..................$using_oggvorbis"
echo "opus.......................$using_opus"
echo "sndfile....................$using_sndfile"
if test "x$using_sndfile" = "xyes"; then
echo " dlopen sndfile............$enable_dl_sndfile"
fi
echo "wavpack....................$using_wavpack"
echo
echo "OTHER OPTIONS"
echo "prefer curl to wget........$using_curl"
echo "dolbyb support.............$using_dolbyb $dolbyb_option"
echo "ebur128 support............$using_ebur128 $ebur128_option"
echo "ffmpeg support.............$using_ffmpeg"
echo "ladspa effects.............$using_ladspa"
echo "magic support..............$using_magic"
echo "png support................$using_png"
echo "FFTW support...............$using_fftw"
echo "speexdsp support...........$using_speexdsp"
if test "x$using_speexdsp" = "xyes"; then
echo " dlopen speexdsp...........$enable_dl_speexdsp"
fi
if test "x$OPENMP_CFLAGS" = "x"; then
echo "OpenMP support.............no"
else
echo "OpenMP support.............yes, $OPENMP_CFLAGS"
fi
echo
echo "Configure finished.  Do 'make -s && make install' to compile and install SoX."
echo
