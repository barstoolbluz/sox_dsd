# Copyright (C) 2006 Reuben Thomas <rrt@sc3d.org>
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

## Process this file with automake to produce Makefile.in

# Sources under resonator/ keep their objects beside them.
AUTOMAKE_OPTIONS = subdir-objects

RM = rm -f

AM_CPPFLAGS = -DLADSPA_PATH="\"@LADSPA_PATH@\""
AM_CFLAGS = @WARN_CFLAGS@ #-Werror

if HAVE_LIBLTDL
# This is being used as a short cut to turn off versioning of ALL dynamic
# fmt libraries.  If any fmt ever needs to add a specific LDFLAGS
# then it will need to also add -avoid-version because AM_LDFLAGS
# is ignored when you specify a more specific one.
# We want to version libsox_ng and we are OK because they
# have a more specific LDFLAGS that includes -version-info.
AM_LDFLAGS = -avoid-version -module @APP_LDFLAGS@
AM_CPPFLAGS += -DPKGLIBDIR="\"$(pkglibdir)\""
endif
if HAVE_WIN32_LTDL
# Must match line above.
AM_LDFLAGS = -avoid-version -module
AM_CPPFLAGS += -DPKGLIBDIR="\"$(pkglibdir)\""
endif

# Pass flags from --enable-silent-libtool
LIBTOOL = @LIBTOOL@ @LIBTOOLFLAGS@

if HAVE_DISTRO
AM_CPPFLAGS += -DDISTRO="\"@DISTRO@\""
endif



#########################
# SoX - the application #
#########################

bin_PROGRAMS = sox
EXTRA_PROGRAMS = example0 example1 example2 example3 example4 example5 example6 sox_sample_test

if HAVE_SNDFILE
EXTRA_PROGRAMS += sparse_file_test
SPARSE_FILE_TEST = sparse_file_test$(EXEEXT)
sparse_file_test_SOURCES = sparse_file_test.c
sparse_file_test_CFLAGS = @WARN_CFLAGS@ @SNDFILE_CFLAGS@
sparse_file_test_LDADD = $(sox_LDADD) $(SNDFILE_LIBS)
endif
lib_LTLIBRARIES = libsox_ng.la
include_HEADERS = sox_ng.h sox_dsd.h
sox_SOURCES = sox_ng.c coremath/exp10.c
# Phase08: private admission and cancellation driver linked against the same
# production libsox. Uninstalled; only check-pcm64 asks to build it. Ordinary
# src/sox never compiles either diagnostic callback or cancellation hooks.
EXTRA_PROGRAMS += sox_p08_qualification
sox_p08_qualification_SOURCES = sox_ng.c coremath/exp10.c ../tests/pcm64/qualification/sox_fenv_wrapper.c
sox_p08_qualification_CFLAGS = @WARN_CFLAGS@ -DSOX_P08_ADMISSION_TEST_BUILD -DSOX_P08_CANCEL_TEST_BUILD -Dmain=sox_p08_original_main
sox_p08_qualification_LDADD = libsox_ng.la -lm
if HAVE_WIN32_GLOB
sox_SOURCES += win32-glob.c win32-glob.h
endif
sox_LDADD = libsox_ng.la
example0_SOURCES = example0.c
example1_SOURCES = example1.c
example2_SOURCES = example2.c
example3_SOURCES = example3.c
example4_SOURCES = example4.c
example5_SOURCES = example5.c
example6_SOURCES = example6.c
sox_sample_test_SOURCES = sox_sample_test.c sox_sample_test.h
sox_sample_test_DEPENDENCIES = $(SPARSE_FILE_TEST)



#########################################################
# libsox_ng - file format, effects, and utility library #
#########################################################

# Format handlers and utils source
libsox_ng_la_SOURCES = adpcms.c adpcms.h aiff.c aiff.h cvsd.c cvsd.h cvsdfilt.h \
	g711.c g711.h g721.c g723_24.c g723_40.c g72x.c g72x.h vox.c vox.h \
	mod.c mod.h mod-tabs.c msupcm.c mul.c raw.c raw.h \
	formats.c formats.h formats_i.c sox_i.h pcm_f64.c pcm_f64.h pcm_f64_io.c pcm_f64_io.h dsd_coremath_gain.h coremath/exp10.c coremath/exp10-llp64.patch coremath/README.md dsd_f64.c dsd_f64_chain.c effects_f64.h dsd_f64.h dsd_f64_batch.c dsd_f64_batch.h dsd_f64_decode.c dsd_f64_decode.h dsd_team.c dsd_team.h dsd.h dsd.c dsd_packed.c dsd_packed.h dsd_words.h dsd_plan.c dsd_stats.c dsd_stats.h dsdstat.c dsd_decode.c dsd_decode.h dsd_edge.c dsd_edge.h dsd_edge_neon.c dsd_public.c dsd_lane.c dsdpcm.c pcmdsd.c pcmdsd.h pcmdsd_coeffs.h pcmdsd_coeffs_112.h pcmdsd_guards.h rate_internal.h dsd_kernels_scalar.c dsd_fir_batch.c dsd_fir_batch.h dsd_dispatch.c dsd_kernels.h sdm_normal_commit_i.h dsd_coeffs.h dsd_coeffs_112.h sox_dsd.h dsd_layout_i.h dsd_layout_query.h dsd_layout.c wav-size.h keymap.c \
	xmalloc.c xmalloc.h getopt.c util.c util.h libsox_ng.c libsox_i.c \
	sox-fmt.c soxomp.h win32-unicode.c win32-unicode.h

# Effects source
libsox_ng_la_SOURCES += \
	band.h bend.c biquad.c biquad.h biquads.c \
        centercut.c chorus.c compand.c compandt.c compandt.h contrast.c \
        dcshift.c delay.c dft_filter.c dft_filter.h dither.c dither.h dither_flow.h \
        dolbyb.c dop.c downsample.c \
        earwax.c echo.c echos.c \
        effects.c effects.h effects_i.c effects_i_dsp.c \
        coremath/phase/exp-private.c coremath/phase/log-private.c coremath/phase/atan2-private.c coremath/phase/phase-math.h \
        fade.c ffmpeg.c fft4g.c fft4g.h dsd_compat_math/legacy-trig.c dsd_compat_math/legacy-trig.h dsd_compat_math/legacy-trig-i.h dsd_compat_math/legacy-table.h dsd_compat_math/gen-table.py dsd_compat_math/README.md dsd_compat_math/COPYING.LESSER r7_spectral.h fifo.c fifo.h \
        fir.c firfit.c flanger.c \
        gain.c hilbert.c input.c ladspa.h ladspa.c loudness.c \
        mcompand.c mcompand_xover.h noiseprof.c noisered.c noisered.h \
        output.c overdrive.c pad.c phaser.c \
        rate.c rate_filters.h rate_half_fir.h rate_poly_fir0.h rate_poly_fir.h \
	remix.c repeat.c reverb.c reverse.c \
        saturation.c silence.c sinc.c sdm.c sdm.h sdm_x86.h \
        softvol.c softvol.h speed.c speexdsp.c splice.c stat.c stats.c \
        stretch.c swap.c synth.c \
        tempo.c tremolo.c trim.c upsample.c vad.c vol.c \
	ignore-warning.h
if HAVE_PNG
    libsox_ng_la_SOURCES += spectrogram.c
endif

# Libraries required by libsox_ng for file handlers, effects, or utils;
# regardless if libltdl is used or not.
libsox_ng_la_LIBADD = @PNG_LIBS@
if HAVE_MAGIC
libsox_ng_la_LIBADD += @MAGIC_LIBS@
endif
if HAVE_FFTW
libsox_ng_la_LIBADD += @FFTW_LIBS@
endif
if HAVE_SPEEXDSP
libsox_ng_la_LIBADD += @SPEEXDSP_LIBS@
endif

# P11: keep SIMD instructions out of dispatcher/startup/scalar objects. Both
# convenience libraries are folded into libsox_ng and do not add installed ABI.
# -fno-lto prevents cross-ISA inlining in builds enabling global LTO.
if HAVE_DSD_SSE2
noinst_LTLIBRARIES = libdsd_kernels_sse2.la
libdsd_kernels_sse2_la_SOURCES = dsd_kernels_sse2.c dsd_kernels.h sdm_normal_commit_i.h sdm_exact_vector_i.h sdm_register_i.h sdm_register_kernel_i.h
libdsd_kernels_sse2_la_CFLAGS = $(WARN_CFLAGS) @DSD_SSE2_CFLAGS@
libsox_ng_la_LIBADD += libdsd_kernels_sse2.la
else
noinst_LTLIBRARIES =
endif
if HAVE_DSD_AVX1
noinst_LTLIBRARIES += libdsd_kernels_avx1.la
libdsd_kernels_avx1_la_SOURCES = dsd_kernels_avx1.c dsd_kernels.h sdm_normal_commit_i.h sdm_exact_vector_i.h sdm_register_i.h sdm_register_kernel_i.h
libdsd_kernels_avx1_la_CFLAGS = $(WARN_CFLAGS) @DSD_AVX1_CFLAGS@
libsox_ng_la_LIBADD += libdsd_kernels_avx1.la
endif
# P12 isolated AVX2: genuine 256-bit lane permutations, no FMA dependency.
if HAVE_DSD_AVX2
noinst_LTLIBRARIES += libdsd_kernels_avx2.la
libdsd_kernels_avx2_la_SOURCES = dsd_kernels_avx2.c dsd_kernels.h sdm_normal_commit_i.h sdm_exact_vector_i.h sdm_register_i.h sdm_register_kernel_i.h
libdsd_kernels_avx2_la_CFLAGS = $(WARN_CFLAGS) @DSD_AVX2_CFLAGS@
libsox_ng_la_LIBADD += libdsd_kernels_avx2.la
endif
# P13: isolated AVX-512F; do not include DQ, BW, VL, FMA or global flags.
if HAVE_DSD_AVX512
noinst_LTLIBRARIES += libdsd_kernels_avx512.la
libdsd_kernels_avx512_la_SOURCES = dsd_kernels_avx512.c dsd_kernels.h sdm_normal_commit_i.h sdm_exact_vector_i.h sdm_register_i.h sdm_register_kernel_i.h
libdsd_kernels_avx512_la_CFLAGS = $(WARN_CFLAGS) @DSD_AVX512_CFLAGS@
libsox_ng_la_LIBADD += libdsd_kernels_avx512.la
endif
# 2.0.0: certified switched-resonator modulators, vendored byte for byte
# with their certificates under resonator/. Their proofs assume IEEE binary64
# with no FMA contraction and no fast-math, so they get their own flags.
noinst_LTLIBRARIES += libdsd_resonator.la
libdsd_resonator_la_SOURCES = dsd_resonator.c dsd_resonator.h \
	resonator/dsd64/src/dsd64_iq.c resonator/dsd64/src/dsd64_iq.h resonator/dsd64/src/constants.h \
	resonator/dsd128/src/dsd128_iq.c resonator/dsd128/src/dsd128_iq.h resonator/dsd128/src/constants.h
libdsd_resonator_la_CFLAGS = $(WARN_CFLAGS) -ffp-contract=off -fno-fast-math -fno-lto
libsox_ng_la_LIBADD += libdsd_resonator.la
# The certified build command is -O3; user CFLAGS come last and would
# override a per-target -O3, so append it to these two objects only. Without
# fast-math or contraction the decisions are identical at -O2 and -O3. The
# targets go through a variable so automake keeps its own compile rules.
RESONATOR_KERNEL_OBJECTS = resonator/dsd64/src/libdsd_resonator_la-dsd64_iq.lo \
	resonator/dsd128/src/libdsd_resonator_la-dsd128_iq.lo
# Override even `make CFLAGS=...`: the GNU make command-line variable must
# not remove strict flags or the certificate's -O3 effective optimization.
$(RESONATOR_KERNEL_OBJECTS): override CFLAGS += $(PCM_F64_STRICT_CFLAGS) -O3
# Only the private native PCM arithmetic, never rate.c or ordinary effects.
src_pcm_f64_object = libsox_ng_la-pcm_f64.lo
$(src_pcm_f64_object) libsox_ng_la-dsd_f64.lo libsox_ng_la-dsd_edge.lo libsox_ng_la-dsd_edge_neon.lo: override CFLAGS += $(PCM_F64_STRICT_CFLAGS)
# CORE-MATH relies on strict binary64 evaluation for the routine itself and
# for argument construction at all five D6 call sites. Setup-time only.
coremath_gain_objects = coremath/libsox_ng_la-exp10.lo libsox_ng_la-gain.lo libsox_ng_la-pcmdsd.lo libsox_ng_la-dsd_plan.lo
# Automake uses unprefixed objects for sox (no per-program CFLAGS).
# The private P08 qualification program has its own prefixed objects.
coremath_program_objects = $(filter %sox_ng.$(OBJEXT) %exp10.$(OBJEXT),$(sox_OBJECTS) $(sox_p08_qualification_OBJECTS))
$(coremath_gain_objects) $(coremath_program_objects): override CFLAGS += $(PCM_F64_STRICT_CFLAGS)

# Legacy-compatible trig is a private, strictly evaluated setup routine.
legacy_trig_objects = dsd_compat_math/libsox_ng_la-legacy-trig.lo
$(legacy_trig_objects): override CFLAGS += $(PCM_F64_STRICT_CFLAGS)
# Strict arithmetic for the private phase routines, not a global math replacement.
phase_math_objects = coremath/phase/libsox_ng_la-exp-private.lo coremath/phase/libsox_ng_la-log-private.lo coremath/phase/libsox_ng_la-atan2-private.lo
$(phase_math_objects): override CFLAGS += $(PCM_F64_STRICT_CFLAGS)

if NATIVE_F64
# Catch unsafe flags passed to make *after* configure (configuring safely is
# insufficient if a developer overrides CFLAGS on a later make invocation).
.PHONY: pcm64-native-flag-gate
# Include effective Automake target flags, not only environment CFLAGS:
# otherwise `make libsox_ng_la_CFLAGS=-ffast-math` bypasses admission.
pcm64-native-flag-gate:
	@for flag in $(CC) $(CFLAGS) $(CPPFLAGS) $(AM_CPPFLAGS) \
	  $(AM_CFLAGS) $(libsox_ng_la_CFLAGS) \
	  $(libdsd_resonator_la_CFLAGS) $(LDFLAGS) $(AM_LDFLAGS) \
	  $(libsox_ng_la_LDFLAGS) $(libdsd_resonator_la_LDFLAGS); do \
	  case "$$flag" in \
	    -Ofast|-ffast-math|-funsafe-math-optimizations|-fassociative-math|\
	    -ffinite-math-only|-fno-signed-zeros|-fno-trapping-math|\
	    -ffp-contract=fast|-ffp-contract=on|-freciprocal-math|\
	    -fexcess-precision=fast|-fno-rounding-math|-flto|-flto=*|\
	    -ffp-model=fast|-fno-honor-infinities|-fno-honor-nans) \
	      echo "unsafe native-f64 build flag: $$flag" >&2; exit 1 ;; \
	  esac; \
	done
# Gate compilation, not just the final link. Otherwise make can build an
# object under rejected flags, leave it behind after the failed link, then
# reuse it on a later safe make (compiler flags are not file dependencies).
# The shared backend, certified resonator and linked SIMD convenience
# libraries all must pass admission before any of their objects are replaced.
# Order-only prerequisites recheck each invocation without forcing a rebuild.
$(libsox_ng_la_OBJECTS) $(libdsd_resonator_la_OBJECTS) \
 $(libdsd_kernels_sse2_la_OBJECTS) $(libdsd_kernels_avx1_la_OBJECTS) \
 $(libdsd_kernels_avx2_la_OBJECTS) $(libdsd_kernels_avx512_la_OBJECTS): | pcm64-native-flag-gate
libsox_ng.la libdsd_resonator.la: | pcm64-native-flag-gate
endif

# R16 SDM-12: strict, isolated arithmetic and ISA-specific objects. The
# target-specific suffix also overrides user-wide optimization/ISA flags.
SDM12_FLAGS = -std=c11 -O3 -fvisibility=hidden -fno-lto -fno-fast-math -fno-associative-math -ffp-contract=off -fexcess-precision=standard @SDM12_BASE_CFLAGS@
SDM12_USER_CFLAGS := $(if @SDM12_BASE_CFLAGS@,$(filter-out -march=% -mtune=% -mcpu=% -mavx% -mno-avx% -mfma% -mno-fma% -mpopcnt -mno-popcnt -msse% -mno-sse% -mbmi% -mno-bmi% -mlzcnt -mno-lzcnt -mf16c -mno-f16c -msha -mno-sha -maes -mno-aes,$(CFLAGS)),$(CFLAGS))
# R4 opt_auto: identical kernel and strict per-object arithmetic. ISA
# selection is internal to the frozen kernel; no global AVX flags.
noinst_LTLIBRARIES += libsdm10.la
libsdm10_la_SOURCES = sdm10/sdm10.c sdm10/sdm10.h sdm10/core_tables.h sdm10/h8_tables.h sdm10/central4567.h sdm10/dominance3.h
libsdm10_la_CPPFLAGS = $(AM_CPPFLAGS) -DSDM10_TEST_TABLES
libsdm10_la_CFLAGS = $(WARN_CFLAGS) $(SDM12_FLAGS)
libsox_ng_la_LIBADD += libsdm10.la
SDM10_OBJECTS = sdm10/libsdm10_la-sdm10.lo
$(SDM10_OBJECTS): override CFLAGS := $(SDM12_USER_CFLAGS) $(SDM12_FLAGS)
# R5 DSD256: frozen source, namespaced and compiled twice. The portable
# dispatcher never inherits the AVX2 tier's instruction-set flags.
noinst_LTLIBRARIES += libsdm256_dispatch.la libsdm256_portable.la
libsdm256_dispatch_la_SOURCES = dsd_sdm256.c dsd_sdm256.h
libsdm256_dispatch_la_CPPFLAGS = $(AM_CPPFLAGS)
libsdm256_dispatch_la_CFLAGS = $(WARN_CFLAGS) $(SDM12_FLAGS)
libsdm256_portable_la_SOURCES = sdm256/portable.c
libsdm256_portable_la_CPPFLAGS = $(AM_CPPFLAGS)
libsdm256_portable_la_CFLAGS = $(WARN_CFLAGS) $(SDM12_FLAGS) -Wno-misleading-indentation
libsox_ng_la_LIBADD += libsdm256_dispatch.la libsdm256_portable.la
SDM256_BASE_OBJECTS = libsdm256_dispatch_la-dsd_sdm256.lo sdm256/libsdm256_portable_la-portable.lo
$(SDM256_BASE_OBJECTS): override CFLAGS := $(SDM12_USER_CFLAGS) $(SDM12_FLAGS)
if HAVE_SDM7_X86
libsdm256_dispatch_la_CPPFLAGS += -DSDM256_X86
noinst_LTLIBRARIES += libsdm256_avx2.la
libsdm256_avx2_la_SOURCES = sdm256/avx2.c
libsdm256_avx2_la_CPPFLAGS = $(AM_CPPFLAGS)
libsdm256_avx2_la_CFLAGS = $(WARN_CFLAGS) $(SDM12_FLAGS) -mavx2 -mpopcnt -Wno-misleading-indentation
libsox_ng_la_LIBADD += libsdm256_avx2.la
SDM256_AVX2_OBJECTS = sdm256/libsdm256_avx2_la-avx2.lo
$(SDM256_AVX2_OBJECTS): override CFLAGS := $(SDM12_USER_CFLAGS) $(SDM12_FLAGS) -mavx2 -mpopcnt
endif

# DSD1024 R10: separate translation units, strict arithmetic, baseline dispatcher.
noinst_LTLIBRARIES += libsdm1024_dispatch.la libsdm1024_portable.la
libsdm1024_dispatch_la_SOURCES = dsd_sdm1024.c dsd_sdm1024.h
libsdm1024_dispatch_la_CPPFLAGS = $(AM_CPPFLAGS)
libsdm1024_dispatch_la_CFLAGS = $(WARN_CFLAGS) $(SDM12_FLAGS)
libsdm1024_portable_la_SOURCES = sdm1024/tree_portable.c
libsdm1024_portable_la_CPPFLAGS = $(AM_CPPFLAGS)
libsdm1024_portable_la_CFLAGS = $(WARN_CFLAGS) $(SDM12_FLAGS)
libsox_ng_la_LIBADD += libsdm1024_dispatch.la libsdm1024_portable.la
SDM1024_BASE_OBJECTS = libsdm1024_dispatch_la-dsd_sdm1024.lo sdm1024/libsdm1024_portable_la-tree_portable.lo
$(SDM1024_BASE_OBJECTS): override CFLAGS := $(SDM12_USER_CFLAGS) $(SDM12_FLAGS)
if HAVE_SDM7_X86
libsdm1024_dispatch_la_CPPFLAGS += -DSDM1024_X86
noinst_LTLIBRARIES += libsdm1024_avx.la
libsdm1024_avx_la_SOURCES = sdm1024/tree_avx.c sdm1024/tree_avx_pair.c
libsdm1024_avx_la_CPPFLAGS = $(AM_CPPFLAGS)
libsdm1024_avx_la_CFLAGS = $(WARN_CFLAGS) $(SDM12_FLAGS) -mavx -mno-avx2 -mno-fma
libsox_ng_la_LIBADD += libsdm1024_avx.la
SDM1024_AVX_OBJECTS = sdm1024/libsdm1024_avx_la-tree_avx.lo sdm1024/libsdm1024_avx_la-tree_avx_pair.lo
$(SDM1024_AVX_OBJECTS): override CFLAGS := $(SDM12_USER_CFLAGS) $(SDM12_FLAGS) -mavx -mno-avx2 -mno-fma
noinst_LTLIBRARIES += libsdm1024_avx2.la
libsdm1024_avx2_la_SOURCES = sdm1024/tree_avx2.c sdm1024/tree_avx2_pair.c
libsdm1024_avx2_la_CPPFLAGS = $(AM_CPPFLAGS)
libsdm1024_avx2_la_CFLAGS = $(WARN_CFLAGS) $(SDM12_FLAGS) -mavx2 -mno-fma
libsox_ng_la_LIBADD += libsdm1024_avx2.la
SDM1024_AVX2_OBJECTS = sdm1024/libsdm1024_avx2_la-tree_avx2.lo sdm1024/libsdm1024_avx2_la-tree_avx2_pair.lo
$(SDM1024_AVX2_OBJECTS): override CFLAGS := $(SDM12_USER_CFLAGS) $(SDM12_FLAGS) -mavx2 -mno-fma
noinst_LTLIBRARIES += libsdm1024_vl.la
libsdm1024_vl_la_SOURCES = sdm1024/tree_vl.c sdm1024/tree_vl_pair.c
libsdm1024_vl_la_CPPFLAGS = $(AM_CPPFLAGS)
libsdm1024_vl_la_CFLAGS = $(WARN_CFLAGS) $(SDM12_FLAGS) -mavx512f -mavx512vl -mavx2
libsox_ng_la_LIBADD += libsdm1024_vl.la
SDM1024_VL_OBJECTS = sdm1024/libsdm1024_vl_la-tree_vl.lo sdm1024/libsdm1024_vl_la-tree_vl_pair.lo
$(SDM1024_VL_OBJECTS): override CFLAGS := $(SDM12_USER_CFLAGS) $(SDM12_FLAGS) -mavx512f -mavx512vl -mavx2
noinst_LTLIBRARIES += libsdm1024_fma.la
libsdm1024_fma_la_SOURCES = sdm1024/tree_fma.c sdm1024/tree_fma_pair.c
libsdm1024_fma_la_CPPFLAGS = $(AM_CPPFLAGS)
libsdm1024_fma_la_CFLAGS = $(WARN_CFLAGS) $(SDM12_FLAGS) -mavx2 -mfma
libsox_ng_la_LIBADD += libsdm1024_fma.la
SDM1024_FMA_OBJECTS = sdm1024/libsdm1024_fma_la-tree_fma.lo sdm1024/libsdm1024_fma_la-tree_fma_pair.lo
$(SDM1024_FMA_OBJECTS): override CFLAGS := $(SDM12_USER_CFLAGS) $(SDM12_FLAGS) -mavx2 -mfma
noinst_LTLIBRARIES += libsdm1024_zmm.la
libsdm1024_zmm_la_SOURCES = sdm1024/tree_zmm.c sdm1024/tree_zmm_pair.c
libsdm1024_zmm_la_CPPFLAGS = $(AM_CPPFLAGS)
libsdm1024_zmm_la_CFLAGS = $(WARN_CFLAGS) $(SDM12_FLAGS) -mavx512f
libsox_ng_la_LIBADD += libsdm1024_zmm.la
SDM1024_ZMM_OBJECTS = sdm1024/libsdm1024_zmm_la-tree_zmm.lo sdm1024/libsdm1024_zmm_la-tree_zmm_pair.lo
$(SDM1024_ZMM_OBJECTS): override CFLAGS := $(SDM12_USER_CFLAGS) $(SDM12_FLAGS) -mavx512f
endif
if HAVE_SDM1024_NEON
libsdm1024_dispatch_la_CPPFLAGS += -DSDM1024_NEON
noinst_LTLIBRARIES += libsdm1024_neon.la
libsdm1024_neon_la_SOURCES = sdm1024/tree_neon.c sdm1024/tree_neon_pair.c
libsdm1024_neon_la_CPPFLAGS = $(AM_CPPFLAGS)
libsdm1024_neon_la_CFLAGS = $(WARN_CFLAGS) $(SDM12_FLAGS)
libsox_ng_la_LIBADD += libsdm1024_neon.la
SDM1024_NEON_OBJECTS = sdm1024/libsdm1024_neon_la-tree_neon.lo sdm1024/libsdm1024_neon_la-tree_neon_pair.lo
$(SDM1024_NEON_OBJECTS): override CFLAGS := $(SDM12_USER_CFLAGS) $(SDM12_FLAGS)
endif

# Fast two-channel paths of the one-bit modulators. Each tier is a separate
# object with the strict arithmetic of the reference kernels; the dispatcher
# has the baseline instruction set.
noinst_LTLIBRARIES += libsdm_lanes.la
libsdm_lanes_la_SOURCES = dsd_sdm_lanes.c dsd_sdm_lanes.h dsd_cascade.c dsd_cascade.h
libsdm_lanes_la_CPPFLAGS = $(AM_CPPFLAGS)
libsdm_lanes_la_CFLAGS = $(WARN_CFLAGS) $(SDM12_FLAGS)
libsox_ng_la_LIBADD += libsdm_lanes.la
SDM_LANES_BASE_OBJECTS = libsdm_lanes_la-dsd_sdm_lanes.lo libsdm_lanes_la-dsd_cascade.lo
$(SDM_LANES_BASE_OBJECTS): override CFLAGS := $(SDM12_USER_CFLAGS) $(SDM12_FLAGS)
if HAVE_SDM7_X86
libsdm_lanes_la_CPPFLAGS += -DSDM_LANES_X86
noinst_LTLIBRARIES += libsdm_lanes_avx2.la libsdm_lanes_avx512.la
SDM_LANES_FLAGS = $(SDM12_FLAGS) -fno-tree-slp-vectorize -fno-tree-ter -mavx2
libsdm_lanes_avx2_la_SOURCES = sdm_lanes/avx2.c
libsdm_lanes_avx2_la_CPPFLAGS = $(AM_CPPFLAGS)
libsdm_lanes_avx2_la_CFLAGS = $(WARN_CFLAGS) $(SDM_LANES_FLAGS)
libsdm_lanes_avx512_la_SOURCES = sdm_lanes/avx512.c
libsdm_lanes_avx512_la_CPPFLAGS = $(AM_CPPFLAGS)
libsdm_lanes_avx512_la_CFLAGS = $(WARN_CFLAGS) $(SDM_LANES_FLAGS) -mavx512f -mavx512vl -mavx512dq
libsox_ng_la_LIBADD += libsdm_lanes_avx2.la libsdm_lanes_avx512.la
# Blocks of the interpolator, four at a time.
noinst_LTLIBRARIES += librate_lanes.la
librate_lanes_la_SOURCES = rate_lanes/avx2.c rate_lanes.h
librate_lanes_la_CPPFLAGS = $(AM_CPPFLAGS)
librate_lanes_la_CFLAGS = $(WARN_CFLAGS) $(SDM_LANES_FLAGS)
libsox_ng_la_LIBADD += librate_lanes.la
# The reconstruction cascade over long spans. Scheduling and expression
# replacement by the compiler spill its registers.
noinst_LTLIBRARIES += libdsd_cascade_avx2.la libdsd_cascade_avx512.la
CASCADE_FLAGS = $(SDM_LANES_FLAGS) -fno-tree-ter -fno-schedule-insns -fno-schedule-insns2
libdsd_cascade_avx2_la_SOURCES = dsd_cascade/avx2.c
libdsd_cascade_avx2_la_CPPFLAGS = $(AM_CPPFLAGS)
libdsd_cascade_avx2_la_CFLAGS = $(WARN_CFLAGS) $(CASCADE_FLAGS)
libdsd_cascade_avx512_la_SOURCES = dsd_cascade/avx512.c
libdsd_cascade_avx512_la_CPPFLAGS = $(AM_CPPFLAGS)
libdsd_cascade_avx512_la_CFLAGS = $(WARN_CFLAGS) $(CASCADE_FLAGS) -mavx512f -mavx512vl
libsox_ng_la_LIBADD += libdsd_cascade_avx2.la libdsd_cascade_avx512.la
CASCADE_AVX2_OBJECTS = dsd_cascade/libdsd_cascade_avx2_la-avx2.lo
$(CASCADE_AVX2_OBJECTS): override CFLAGS := $(SDM12_USER_CFLAGS) $(CASCADE_FLAGS)
CASCADE_AVX512_OBJECTS = dsd_cascade/libdsd_cascade_avx512_la-avx512.lo
$(CASCADE_AVX512_OBJECTS): override CFLAGS := $(SDM12_USER_CFLAGS) $(CASCADE_FLAGS) -mavx512f -mavx512vl
if HAVE_DSD_AVX512
AM_CPPFLAGS += -DLSX_DSD_EDGE_LANES
endif
libdsd_cascade_avx512_la_SOURCES += dsd_edge_lanes.c dsd_edge_lanes.h
EDGE_LANES_OBJECTS = libdsd_cascade_avx512_la-dsd_edge_lanes.lo
$(EDGE_LANES_OBJECTS): override CFLAGS := $(SDM12_USER_CFLAGS) $(SDM_LANES_FLAGS) -mavx512f -mavx512vl
RATE_LANES_OBJECTS = rate_lanes/librate_lanes_la-avx2.lo
$(RATE_LANES_OBJECTS): override CFLAGS := $(SDM12_USER_CFLAGS) $(SDM_LANES_FLAGS)
SDM_LANES_AVX2_OBJECTS = sdm_lanes/libsdm_lanes_avx2_la-avx2.lo
$(SDM_LANES_AVX2_OBJECTS): override CFLAGS := $(SDM12_USER_CFLAGS) $(SDM_LANES_FLAGS)
SDM_LANES_AVX512_OBJECTS = sdm_lanes/libsdm_lanes_avx512_la-avx512.lo
$(SDM_LANES_AVX512_OBJECTS): override CFLAGS := $(SDM12_USER_CFLAGS) $(SDM_LANES_FLAGS) -mavx512f -mavx512vl -mavx512dq
endif

# R15 DSD512: dispatch and each instruction set are separate objects.
SDM512_FLAGS = $(SDM12_FLAGS) -Wno-unused-function
noinst_LTLIBRARIES += libsdm512_dispatch.la libsdm512_portable.la
libsdm512_dispatch_la_SOURCES = dsd_sdm512.c dsd_sdm512.h
libsdm512_dispatch_la_CPPFLAGS = $(AM_CPPFLAGS)
libsdm512_dispatch_la_CFLAGS = $(WARN_CFLAGS) $(SDM512_FLAGS)
libsdm512_portable_la_SOURCES = sdm512/portable.c
libsdm512_portable_la_CPPFLAGS = $(AM_CPPFLAGS)
libsdm512_portable_la_CFLAGS = $(WARN_CFLAGS) $(SDM512_FLAGS)
libsox_ng_la_LIBADD += libsdm512_dispatch.la libsdm512_portable.la
SDM512_BASE_OBJECTS = libsdm512_dispatch_la-dsd_sdm512.lo sdm512/libsdm512_portable_la-portable.lo
$(SDM512_BASE_OBJECTS): override CFLAGS := $(SDM12_USER_CFLAGS) $(SDM512_FLAGS)
if HAVE_SDM7_X86
libsdm512_dispatch_la_CPPFLAGS += -DSDM512_X86
noinst_LTLIBRARIES += libsdm512_avx.la libsdm512_avx2.la
libsdm512_avx_la_SOURCES = sdm512/avx.c
libsdm512_avx_la_CPPFLAGS = $(AM_CPPFLAGS)
libsdm512_avx_la_CFLAGS = $(WARN_CFLAGS) $(SDM512_FLAGS) -mavx -mno-fma -mno-popcnt
libsdm512_avx2_la_SOURCES = sdm512/avx2.c
libsdm512_avx2_la_CPPFLAGS = $(AM_CPPFLAGS)
libsdm512_avx2_la_CFLAGS = $(WARN_CFLAGS) $(SDM512_FLAGS) -mavx2 -mno-fma -mno-popcnt
libsox_ng_la_LIBADD += libsdm512_avx.la libsdm512_avx2.la
SDM512_AVX_OBJECTS = sdm512/libsdm512_avx_la-avx.lo
$(SDM512_AVX_OBJECTS): override CFLAGS := $(SDM12_USER_CFLAGS) $(SDM512_FLAGS) -mavx -mno-fma -mno-popcnt
SDM512_AVX2_OBJECTS = sdm512/libsdm512_avx2_la-avx2.lo
$(SDM512_AVX2_OBJECTS): override CFLAGS := $(SDM12_USER_CFLAGS) $(SDM512_FLAGS) -mavx2 -mno-fma -mno-popcnt
endif
if HAVE_SDM512_AVX512
libsdm512_dispatch_la_CPPFLAGS += -DSDM512_AVX512
noinst_LTLIBRARIES += libsdm512_avx512.la
SDM512_R15_DEFINES = -DBEAM_FAST -DBEAM_PROJECTION -DBEAM_INDEX -DBEAM_BLOCK -DBEAM_BLOCK_FAST -DBEAM_SOA -DBEAM_FACTOR -DBEAM_FACTOR_SOA -DBEAM_FACTOR_TOPK -DBEAM_FACTOR_NETWORK -DBEAM_FULL_COMMIT -DBEAM_FACTOR_PURE -DBEAM_R9_GUARDED -DBEAM_R9_COMMIT -DBEAM_R11_LOWGUARD -DR15_NETWORK_ONLY
libsdm512_avx512_la_SOURCES = sdm512/avx512.c
libsdm512_avx512_la_CPPFLAGS = $(AM_CPPFLAGS) $(SDM512_R15_DEFINES)
libsdm512_avx512_la_CFLAGS = $(WARN_CFLAGS) $(SDM512_FLAGS) @SDM512_AVX512_FLAGS@
libsox_ng_la_LIBADD += libsdm512_avx512.la
SDM512_AVX512_OBJECTS = sdm512/libsdm512_avx512_la-avx512.lo
$(SDM512_AVX512_OBJECTS): override CFLAGS := $(SDM12_USER_CFLAGS) $(SDM512_FLAGS) @SDM512_AVX512_FLAGS@
# The look-ahead planner keeps its source order, which follows the order in
# which its operations become ready (GCC options; Clang ignores them).
noinst_LTLIBRARIES += libsdm512_lanes.la
libsdm512_lanes_la_SOURCES = sdm_lanes/planner512.c
libsdm512_lanes_la_CPPFLAGS = $(AM_CPPFLAGS) $(SDM512_R15_DEFINES)
libsdm512_lanes_la_CFLAGS = $(WARN_CFLAGS) $(SDM512_FLAGS) @SDM512_AVX512_FLAGS@ -fno-schedule-insns2 -fno-tree-ter
libsox_ng_la_LIBADD += libsdm512_lanes.la
SDM512_LANES_OBJECTS = sdm_lanes/libsdm512_lanes_la-planner512.lo
$(SDM512_LANES_OBJECTS): override CFLAGS := $(SDM12_USER_CFLAGS) $(SDM512_FLAGS) @SDM512_AVX512_FLAGS@ -fno-schedule-insns2 -fno-tree-ter
endif



# SDM-7: preserve the frozen sources, namespace each translation unit, and
# keep dispatch and portable entry points at the baseline ISA.
SDM7_FLAGS = $(SDM12_FLAGS) -fopenmp-simd
SDM7_INCLUDES = -I$(srcdir)/sdm7/common -D_GNU_SOURCE
noinst_LTLIBRARIES += libsdm7_dispatch.la libsdm7_portable.la
libsdm7_dispatch_la_SOURCES = dsd_sdm7.c dsd_sdm7.h
libsdm7_dispatch_la_CPPFLAGS = $(AM_CPPFLAGS) $(SDM7_INCLUDES)
libsdm7_dispatch_la_CFLAGS = $(WARN_CFLAGS) $(SDM7_FLAGS)
libsdm7_portable_la_SOURCES = sdm7/portable.c
libsdm7_portable_la_CPPFLAGS = $(AM_CPPFLAGS) $(SDM7_INCLUDES)
libsdm7_portable_la_CFLAGS = $(WARN_CFLAGS) $(SDM7_FLAGS)
libsox_ng_la_LIBADD += libsdm7_dispatch.la libsdm7_portable.la
SDM7_BASE_OBJECTS = libsdm7_dispatch_la-dsd_sdm7.lo sdm7/libsdm7_portable_la-portable.lo
$(SDM7_BASE_OBJECTS): override CFLAGS := $(SDM12_USER_CFLAGS) $(SDM7_FLAGS)
if HAVE_SDM7_X86
libsdm7_dispatch_la_CPPFLAGS += -DSDM7_X86
# AVX floor: Sandy Bridge-compatible, certified non-fused rank screen.
SDM7_AVX_FLAGS = $(SDM7_FLAGS) -mavx -mssse3 -mpopcnt
SDM7_AVX2_FLAGS = $(SDM7_FLAGS) -mavx2 -mfma -mbmi2 -mpopcnt
noinst_LTLIBRARIES += libsdm7_avx.la libsdm7_avx2.la
libsdm7_avx_la_SOURCES = sdm7/avx.c
libsdm7_avx_la_CPPFLAGS = $(AM_CPPFLAGS) $(SDM7_INCLUDES) -I$(srcdir)/sdm7/avx
libsdm7_avx_la_CFLAGS = $(WARN_CFLAGS) $(SDM7_AVX_FLAGS)
libsdm7_avx2_la_SOURCES = dsd_sdm7_avx2_wrapper.c
libsdm7_avx2_la_CPPFLAGS = $(AM_CPPFLAGS) $(SDM7_INCLUDES) -I$(srcdir)/sdm7/avx2_fast
libsdm7_avx2_la_CFLAGS = $(WARN_CFLAGS) $(SDM7_AVX2_FLAGS)
libsox_ng_la_LIBADD += libsdm7_avx.la libsdm7_avx2.la
SDM7_AVX_OBJECTS = sdm7/libsdm7_avx_la-avx.lo
$(SDM7_AVX_OBJECTS): override CFLAGS := $(SDM12_USER_CFLAGS) $(SDM7_AVX_FLAGS)
SDM7_AVX2_OBJECTS = libsdm7_avx2_la-dsd_sdm7_avx2_wrapper.lo
$(SDM7_AVX2_OBJECTS): override CFLAGS := $(SDM12_USER_CFLAGS) $(SDM7_AVX2_FLAGS)
noinst_LTLIBRARIES += libsdm7_serial.la
libsdm7_serial_la_SOURCES = sdm7/serial.c
libsdm7_serial_la_CPPFLAGS = $(AM_CPPFLAGS) $(SDM7_INCLUDES) -I$(srcdir)/sdm7/serial
libsdm7_serial_la_CFLAGS = $(WARN_CFLAGS) $(SDM7_FLAGS)
libsox_ng_la_LIBADD += libsdm7_serial.la
SDM7_SERIAL_OBJECTS = sdm7/libsdm7_serial_la-serial.lo
$(SDM7_SERIAL_OBJECTS): override CFLAGS := $(SDM12_USER_CFLAGS) $(SDM7_FLAGS)
if HAVE_SDM7_WORKERS
libsdm7_dispatch_la_CPPFLAGS += -DSDM7_X86_WORKERS
libsdm7_avx2_la_CPPFLAGS += -DSDM7_AVX2_WORKERS
libsdm7_avx2_la_CFLAGS += -pthread
noinst_LTLIBRARIES += libsdm7_weighted.la
libsdm7_weighted_la_SOURCES = dsd_sdm7_weighted_wrapper.c
libsdm7_weighted_la_CPPFLAGS = $(AM_CPPFLAGS) $(SDM7_INCLUDES) -I$(srcdir)/sdm7/weighted
libsdm7_weighted_la_CFLAGS = $(WARN_CFLAGS) $(SDM7_FLAGS) -pthread
libsox_ng_la_LIBADD += libsdm7_weighted.la
SDM7_WEIGHTED_OBJECTS = libsdm7_weighted_la-dsd_sdm7_weighted_wrapper.lo
$(SDM7_WEIGHTED_OBJECTS): override CFLAGS := $(SDM12_USER_CFLAGS) $(SDM7_FLAGS) -pthread
noinst_LTLIBRARIES += libsdm7_stagger.la
libsdm7_stagger_la_SOURCES = dsd_sdm7_stagger_wrapper.c
libsdm7_stagger_la_CPPFLAGS = $(AM_CPPFLAGS) $(SDM7_INCLUDES) -I$(srcdir)/sdm7/stagger
libsdm7_stagger_la_CFLAGS = $(WARN_CFLAGS) $(SDM7_FLAGS) -pthread
libsox_ng_la_LIBADD += libsdm7_stagger.la
SDM7_STAGGER_OBJECTS = libsdm7_stagger_la-dsd_sdm7_stagger_wrapper.lo
$(SDM7_STAGGER_OBJECTS): override CFLAGS := $(SDM12_USER_CFLAGS) $(SDM7_FLAGS) -pthread
endif
endif
SDM12_INCLUDES = -I$(srcdir)/sdm12/predictive -I$(srcdir)/sdm12/r7
SDM12_FMA_FLAGS = @SDM12_TUNE_CFLAGS@ -mavx512f -mavx512dq -mavx512vl -mfma -mpopcnt
noinst_LTLIBRARIES += libsdm12_scalar.la
libsdm12_scalar_la_SOURCES = sdm12/predictive/beam12.c
libsdm12_scalar_la_CPPFLAGS = $(AM_CPPFLAGS) $(SDM12_INCLUDES) -Dbeam12_process=beam12_scalar_process
libsdm12_scalar_la_CFLAGS = $(WARN_CFLAGS) $(SDM12_FLAGS)
libsox_ng_la_LIBADD += libsdm12_scalar.la
SDM12_SCALAR_OBJECTS = sdm12/predictive/libsdm12_scalar_la-beam12.lo
$(SDM12_SCALAR_OBJECTS): override CFLAGS := $(SDM12_USER_CFLAGS) $(SDM12_FLAGS)
noinst_LTLIBRARIES += libsdm12_dispatch.la
libsdm12_dispatch_la_SOURCES = sdm12/r16/dispatch.c dsd_sdm12.c dsd_sdm12.h
libsdm12_dispatch_la_CPPFLAGS = $(AM_CPPFLAGS) $(SDM12_INCLUDES)
libsdm12_dispatch_la_CFLAGS = $(WARN_CFLAGS) $(SDM12_FLAGS)
libsox_ng_la_LIBADD += libsdm12_dispatch.la
SDM12_DISPATCH_OBJECTS = sdm12/r16/libsdm12_dispatch_la-dispatch.lo libsdm12_dispatch_la-dsd_sdm12.lo
$(SDM12_DISPATCH_OBJECTS): override CFLAGS := $(SDM12_USER_CFLAGS) $(SDM12_FLAGS)
if HAVE_SDM12_FULL
libsdm12_dispatch_la_CPPFLAGS += -DBEAM12_X86_BACKENDS
noinst_LTLIBRARIES += libsdm12_avx2.la
libsdm12_avx2_la_SOURCES = sdm12/r2/beam12_partial.c
libsdm12_avx2_la_CPPFLAGS = $(AM_CPPFLAGS) $(SDM12_INCLUDES) -Dbeam12_init=beam12_avx2_init -Dbeam12_validate=beam12_avx2_validate -Dbeam12_process=beam12_avx2_process
libsdm12_avx2_la_CFLAGS = $(WARN_CFLAGS) $(SDM12_FLAGS) -mavx2 -mno-fma
libsox_ng_la_LIBADD += libsdm12_avx2.la
SDM12_AVX2_OBJECTS = sdm12/r2/libsdm12_avx2_la-beam12_partial.lo
$(SDM12_AVX2_OBJECTS): override CFLAGS := $(SDM12_USER_CFLAGS) $(SDM12_FLAGS) -mavx2 -mno-fma
noinst_LTLIBRARIES += libsdm12_avx512.la
libsdm12_avx512_la_SOURCES = sdm12/r3/beam12_optimized.c
libsdm12_avx512_la_CPPFLAGS = $(AM_CPPFLAGS) $(SDM12_INCLUDES) -Dbeam12_init=beam12_avx512_init -Dbeam12_validate=beam12_avx512_validate -Dbeam12_process=beam12_avx512_process
libsdm12_avx512_la_CFLAGS = $(WARN_CFLAGS) $(SDM12_FLAGS) @SDM12_R3_CFLAGS@
libsox_ng_la_LIBADD += libsdm12_avx512.la
SDM12_AVX512_OBJECTS = sdm12/r3/libsdm12_avx512_la-beam12_optimized.lo
$(SDM12_AVX512_OBJECTS): override CFLAGS := $(SDM12_USER_CFLAGS) $(SDM12_FLAGS) @SDM12_R3_CFLAGS@
noinst_LTLIBRARIES += libsdm12_triangular.la
libsdm12_triangular_la_SOURCES = sdm12/r4/beam12_triangular.c
libsdm12_triangular_la_CPPFLAGS = $(AM_CPPFLAGS) $(SDM12_INCLUDES) -Dbeam12_init=beam12_triangular_init -Dbeam12_validate=beam12_triangular_validate -Dbeam12_process=beam12_triangular_process
libsdm12_triangular_la_CFLAGS = $(WARN_CFLAGS) $(SDM12_FLAGS) $(SDM12_FMA_FLAGS)
libsox_ng_la_LIBADD += libsdm12_triangular.la
SDM12_TRIANGULAR_OBJECTS = sdm12/r4/libsdm12_triangular_la-beam12_triangular.lo
$(SDM12_TRIANGULAR_OBJECTS): override CFLAGS := $(SDM12_USER_CFLAGS) $(SDM12_FLAGS) $(SDM12_FMA_FLAGS)
noinst_LTLIBRARIES += libsdm12_rank9.la
libsdm12_rank9_la_SOURCES = sdm12/r5/beam12_rank9.c
libsdm12_rank9_la_CPPFLAGS = $(AM_CPPFLAGS) $(SDM12_INCLUDES) -Dbeam12_init=beam12_rank9_init -Dbeam12_validate=beam12_rank9_validate -Dbeam12_process=beam12_rank9_process
libsdm12_rank9_la_CFLAGS = $(WARN_CFLAGS) $(SDM12_FLAGS) $(SDM12_FMA_FLAGS)
libsox_ng_la_LIBADD += libsdm12_rank9.la
SDM12_RANK9_OBJECTS = sdm12/r5/libsdm12_rank9_la-beam12_rank9.lo
$(SDM12_RANK9_OBJECTS): override CFLAGS := $(SDM12_USER_CFLAGS) $(SDM12_FLAGS) $(SDM12_FMA_FLAGS)
noinst_LTLIBRARIES += libsdm12_rank6.la
libsdm12_rank6_la_SOURCES = sdm12/r6/beam12_rank6.c
libsdm12_rank6_la_CPPFLAGS = $(AM_CPPFLAGS) $(SDM12_INCLUDES) -Dbeam12_init=beam12_rank6_init -Dbeam12_validate=beam12_rank6_validate -Dbeam12_process=beam12_rank6_process
libsdm12_rank6_la_CFLAGS = $(WARN_CFLAGS) $(SDM12_FLAGS) $(SDM12_FMA_FLAGS)
libsox_ng_la_LIBADD += libsdm12_rank6.la
SDM12_RANK6_OBJECTS = sdm12/r6/libsdm12_rank6_la-beam12_rank6.lo
$(SDM12_RANK6_OBJECTS): override CFLAGS := $(SDM12_USER_CFLAGS) $(SDM12_FLAGS) $(SDM12_FMA_FLAGS)
noinst_LTLIBRARIES += libsdm12_rank4.la
libsdm12_rank4_la_SOURCES = sdm12/r7/beam12_rank4.c
libsdm12_rank4_la_CPPFLAGS = $(AM_CPPFLAGS) $(SDM12_INCLUDES) -Dbeam12_init=beam12_rank4_init -Dbeam12_validate=beam12_rank4_validate -Dbeam12_process=beam12_rank4_process
libsdm12_rank4_la_CFLAGS = $(WARN_CFLAGS) $(SDM12_FLAGS) $(SDM12_FMA_FLAGS)
libsox_ng_la_LIBADD += libsdm12_rank4.la
SDM12_RANK4_OBJECTS = sdm12/r7/libsdm12_rank4_la-beam12_rank4.lo
$(SDM12_RANK4_OBJECTS): override CFLAGS := $(SDM12_USER_CFLAGS) $(SDM12_FLAGS) $(SDM12_FMA_FLAGS)
noinst_LTLIBRARIES += libsdm12_fma.la
libsdm12_fma_la_SOURCES = sdm12/r8/beam12_fma.c
libsdm12_fma_la_CPPFLAGS = $(AM_CPPFLAGS) $(SDM12_INCLUDES) -Dbeam12_init=beam12_fma_init -Dbeam12_validate=beam12_fma_validate -Dbeam12_process=beam12_fma_process
libsdm12_fma_la_CFLAGS = $(WARN_CFLAGS) $(SDM12_FLAGS) $(SDM12_FMA_FLAGS)
libsox_ng_la_LIBADD += libsdm12_fma.la
SDM12_FMA_OBJECTS = sdm12/r8/libsdm12_fma_la-beam12_fma.lo
$(SDM12_FMA_OBJECTS): override CFLAGS := $(SDM12_USER_CFLAGS) $(SDM12_FLAGS) $(SDM12_FMA_FLAGS)
noinst_LTLIBRARIES += libsdm12_plan.la
libsdm12_plan_la_SOURCES = dsd_sdm12_plan_wrapper.c
libsdm12_plan_la_CPPFLAGS = $(AM_CPPFLAGS) $(SDM12_INCLUDES) -Dbeam12_init=beam12_plan_init -Dbeam12_validate=beam12_plan_validate -DR16_FULL
libsdm12_plan_la_CFLAGS = $(WARN_CFLAGS) $(SDM12_FLAGS) $(SDM12_FMA_FLAGS) -pthread
libsox_ng_la_LIBADD += libsdm12_plan.la
SDM12_PLAN_OBJECTS = libsdm12_plan_la-dsd_sdm12_plan_wrapper.lo
$(SDM12_PLAN_OBJECTS): override CFLAGS := $(SDM12_USER_CFLAGS) $(SDM12_FLAGS) $(SDM12_FMA_FLAGS) -pthread
noinst_LTLIBRARIES += libsdm12_gather.la
libsdm12_gather_la_SOURCES = sdm12/r16/beam12_gather.c
libsdm12_gather_la_CPPFLAGS = $(AM_CPPFLAGS) $(SDM12_INCLUDES) -Dbeam12_init=beam12_r9_gather_init -Dbeam12_validate=beam12_r9_gather_validate -Dbeam12_process=beam12_r9_gather_process -DR16_FULL
libsdm12_gather_la_CFLAGS = $(WARN_CFLAGS) $(SDM12_FLAGS) $(SDM12_FMA_FLAGS)
libsox_ng_la_LIBADD += libsdm12_gather.la
SDM12_GATHER_OBJECTS = sdm12/r16/libsdm12_gather_la-beam12_gather.lo
$(SDM12_GATHER_OBJECTS): override CFLAGS := $(SDM12_USER_CFLAGS) $(SDM12_FLAGS) $(SDM12_FMA_FLAGS)
libsox_ng_la_LIBADD += -lpthread
endif
noinst_HEADERS = sdm12/predictive/beam12.h \
	sdm12/r16/asm_hot.h \
	sdm12/r16/beam12_speculative.h \
	sdm12/r16/commit_batch.h \
	sdm12/r16/exact_next.h \
	sdm12/r16/guard_schedule.h \
	sdm12/r16/packed_population.h \
	sdm12/r16/physical_r.h \
	sdm12/r16/spec_scheduler.h \
	sdm12/r4/qr_tables.h \
	sdm12/r5/rank_tables.h \
	sdm12/r6/rank6_tables.h \
	sdm12/r6/transposed.h \
	sdm12/r7/frozen.h \
	sdm12/r7/rank4_tables.h \
	sdm12/r7/tail_transposed.h

libsox_ng_la_LIBADD += @GOMP_LIBS@

libsox_ng_la_CFLAGS = @WARN_CFLAGS@
libsox_ng_la_LDFLAGS = @APP_LDFLAGS@ -version-info @SHLIB_VERSION@ \
  -export-symbols-regex '^((sox|lsx)_.*|create_lpc10_(en|de)coder_state|lpc10_(en|de)code|gsm_(create|destroy|encode|decode)|pcm_f64_(format_init|frame_storage|is_failure|status_name))$$'

if HAVE_WIN32_LTDL
  libsox_ng_la_SOURCES += win32-ltdl.c win32-ltdl.h
endif

if HAVE_LIBLTDL
  libsox_ng_la_CFLAGS += $(LTDLINCL)
  libsox_ng_la_LDFLAGS += $(LIBLTDL)
endif



############################
# libsox_ng - File Formats #
############################

# Uncomment for bit-rot detection on linux
#libsox_ng_la_SOURCES += coreaudio.c sndio.c sunaudio.c
#libsox_ng_la_CFLAGS += -Ibit-rot

libsox_ng_la_SOURCES += raw-fmt.c \
  f4-fmt.c f8-fmt.c s1-fmt.c s2-fmt.c s3-fmt.c s4-fmt.c \
  u1-fmt.c u2-fmt.c u3-fmt.c u4-fmt.c al-fmt.c la-fmt.c ul-fmt.c lu-fmt.c \
  8svx.c adpcm.c adpcm.h aiff-fmt.c aifc-fmt.c au.c avr.c cdr.c cvsd-fmt.c \
  dat.c dsf.c dsdiff.c dvms-fmt.c gsrt.c hcom.c htk.c id3.c id3.h \
  ima-fmt.c ima_rw.c ima_rw.h maud.c nsp.c nulfile.c prc.c \
  sf.c smp.c sounder.c soundtool.c sphere.c tx16w.c \
  voc.c vox-fmt.c wav.c wav-formats.h wve.c xa.c

libsox_ng_la_LIBADD += @DOLBYB_LIBS@ @LIBDOLBYB_LIBADD@
libsox_ng_la_LIBADD += @EBUR128_LIBS@ @LIBEBUR128_LIBADD@
libsox_ng_la_LIBADD += @GSM_LIBS@ @LIBGSM_LIBADD@
libsox_ng_la_LIBADD += @LPC10_LIBS@ @LIBLPC10_LIBADD@

if HAVE_ID3TAG
  libsox_ng_la_LIBADD += @ID3_LIBS@
endif

pkglib_LTLIBRARIES =

include optional-fmts.am



# example programs will need same link options as sox does.
example0_LDADD = ${sox_LDADD}
example1_LDADD = ${sox_LDADD}
example2_LDADD = ${sox_LDADD}
example3_LDADD = ${sox_LDADD}
example4_LDADD = ${sox_LDADD}
example5_LDADD = ${sox_LDADD}
example6_LDADD = ${sox_LDADD}

EXTRA_DIST = monkey.wav optional-fmts.am \
  coremath/phase/exp/exp.c coremath/phase/log/log.c coremath/phase/log/dint.h coremath/phase/atan2/atan2.c coremath/phase/atan2/tint.h coremath/phase/README.md \
	     tests.sh testall.sh tests.bat testall.bat test-comments

# Canonical companion names plus _ng compatibility entry points.
all: sox$(EXEEXT) play$(EXEEXT) rec$(EXEEXT) soxi$(EXEEXT) play_ng$(EXEEXT) rec_ng$(EXEEXT) soxi_ng$(EXEEXT)

play$(EXEEXT) rec$(EXEEXT) play_ng$(EXEEXT) rec_ng$(EXEEXT): sox$(EXEEXT)
	@if test "$(PLAYRECLINKS)" = "yes"; then \
		$(RM) $@ && $(LN_S) sox$(EXEEXT) $@; \
	fi

soxi$(EXEEXT) soxi_ng$(EXEEXT): sox$(EXEEXT)
	@if test "$(SYMLINKS)" = "yes"; then \
		$(RM) $@ && $(LN_S) sox$(EXEEXT) $@; \
	fi

install-exec-hook:
	@if test "$(PLAYRECLINKS)" = "yes"; then \
		cd $(DESTDIR)$(bindir); \
		$(RM) play$(EXEEXT) rec$(EXEEXT) play_ng$(EXEEXT) rec_ng$(EXEEXT); \
		$(LN_S) sox$(EXEEXT) play$(EXEEXT); \
		$(LN_S) sox$(EXEEXT) rec$(EXEEXT); \
		$(LN_S) sox$(EXEEXT) play_ng$(EXEEXT); \
		$(LN_S) sox$(EXEEXT) rec_ng$(EXEEXT); \
	fi
	@if test "$(SYMLINKS)" = "yes"; then \
		cd $(DESTDIR)$(bindir); \
		$(RM) soxi$(EXEEXT) soxi_ng$(EXEEXT); \
		$(LN_S) sox$(EXEEXT) soxi$(EXEEXT); \
		$(LN_S) sox$(EXEEXT) soxi_ng$(EXEEXT); \
	fi
	@if test "$(REPLACE)" = "yes"; then \
		cd $(DESTDIR)$(libdir); \
		if test -f libsox_ng.a; then \
			$(RM) libsox.a; $(LN_S) libsox_ng.a libsox.a; \
		fi; \
		if test -f libsox_ng.la; then \
			$(RM) libsox.la; $(LN_S) libsox_ng.la libsox.la; \
		fi; \
		if test -f libsox_ng.so; then \
			$(RM) libsox.so; $(LN_S) libsox_ng.so libsox.so; \
		fi; \
	fi

install-data-hook:
	@if test "$(REPLACE)" = "yes"; then \
		cd $(DESTDIR)$(includedir); \
		$(RM) sox.h; $(LN_S) sox_ng.h sox.h; \
	fi

uninstall-hook:
	@if test "$(PLAYRECLINKS)" = "yes"; then \
		cd $(DESTDIR)$(bindir); $(RM) play$(EXEEXT) rec$(EXEEXT) play_ng$(EXEEXT) rec_ng$(EXEEXT); \
	fi
	@if test "$(SYMLINKS)" = "yes"; then \
		cd $(DESTDIR)$(bindir); $(RM) soxi$(EXEEXT) soxi_ng$(EXEEXT); \
	fi
	@if test "$(REPLACE)" = "yes"; then \
		cd $(DESTDIR)$(includedir); $(RM) sox.h; \
		cd $(DESTDIR)$(libdir); $(RM) libsox.a libsox.la libsox.so; \
	fi

clean-local:
	$(RM) play$(EXEEXT) rec$(EXEEXT) soxi$(EXEEXT) play_ng$(EXEEXT) rec_ng$(EXEEXT) soxi_ng$(EXEEXT)
	$(RM) sox_sample_test$(EXEEXT)
	$(RM) example0$(EXEEXT) example1$(EXEEXT) example2$(EXEEXT) example3$(EXEEXT) example4$(EXEEXT) example5$(EXEEXT) example6$(EXEEXT)

distclean-local:

loc:
	sloccount \
	$(include_HEADERS) \
	$(sox_SOURCES) \
	$(example0_SOURCES) \
	$(example1_SOURCES) \
	$(example2_SOURCES) \
	$(example3_SOURCES) \
	$(example4_SOURCES) \
	$(example5_SOURCES) \
	$(example6_SOURCES) \
	$(sox_sample_test_SOURCES) \
	$(libsox_ng_la_SOURCES)


# Ideally we would use the "check" target so that "make distcheck"
# would run the test suite, but an uninstalled libltdl build cannot
# currently load its formats and effects, so the checks would fail.
installcheck: sox_sample_test $(SPARSE_FILE_TEST)
	$(srcdir)/tests.sh --bindir=$(DESTDIR)${bindir} \
		--libdir=$(DESTDIR)${libdir} \
		--builddir=${builddir} --srcdir=${srcdir}
	$(srcdir)/testall.sh --bindir=$(DESTDIR)${bindir} \
		--libdir=$(DESTDIR)${libdir} \
		--srcdir=${srcdir}

check-am: sox_sample_test $(SPARSE_FILE_TEST)
	sh $(srcdir)/tests.sh

EXTRA_DIST += sdm7/avx/overlap_simd.inc sdm7/avx2.c sdm7/avx2/overlap_simd.inc \
  sdm7/avx2_fast/overlap_simd.inc sdm7/avx2_fast/workers.inc \
  sdm7/common/adaptive-driver.c \
  sdm7/common/block.h \
  sdm7/common/overlap.h \
  sdm7/common/overlap.inc \
  sdm7/common/pinned.inc \
  sdm7/common/predict.h \
  sdm7/common/rank_direct.inc \
  sdm7/common/rank_lyap.inc \
  sdm7/common/sdm7.c \
  sdm7/common/sdm7.h \
  sdm7/common/viability.h \
  sdm7/common/viability_fast.inc \
  sdm7/serial/overlap_simd.inc \
  sdm7/stagger/overlap_simd.inc \
  sdm7/weighted/overlap_simd.inc

EXTRA_DIST += sdm256/fixed-gain.c sdm256/leader-fe64aaaaea.json

EXTRA_DIST += sdm1024/native.h sdm1024/pair_ref.inc sdm1024/mono_byte.inc sdm1024/stereo_byte.inc sdm1024/batch_byte.inc sdm1024/byte_telemetry.h sdm1024/selected-registry.json

EXTRA_DIST += dsd_cascade/kernels.inc sdm_lanes/kernels.inc sdm_lanes/mono.inc sdm_lanes/planner512.inc rate_lanes/blocks.inc
EXTRA_DIST += sdm512/config-data.h sdm512/generate-config.py sdm512/lower-tier.h \
  sdm512/1179bb1a7061a6d95d37e3551d6c11be0038067f95a5cbb86b89468d9e4b61c1.beam \
  sdm512/1179bb1a7061a6d95d37e3551d6c11be0038067f95a5cbb86b89468d9e4b61c1.json \
  sdm512/reference/beam.c sdm512/reference/native.c sdm512/reference/beam_soa.h \
  sdm512/reference/beam_rankset.h sdm512/reference/beam_block.h sdm512/reference/r7_factor.h \
  sdm512/reference/r7_factor_soa.h sdm512/reference/r8_factor_topk.h sdm512/reference/r15_select.h

EXTRA_DIST += sdm7/avx2_fast.c sdm7/weighted.c sdm7/stagger.c sdm12/r16/beam12_plan.c
