EXTRA_DIST = samples.c run_check_staged.py \
  BUG-libsndfile-float-level/README \
  BUG-libsndfile-float-level/run \
  BUG-libsndfile-float-level/sox-f32-minus20.caf \
  BUG-libsndfile-float-level/sox-f32-minus20.w64 \
  BUG-libsndfile-float-level/sox-f64-minus20.caf \
  BUG-libsndfile-float-level/sox-f64-minus20.w64

EXTRA_PROGRAMS = wav_size_state_test

# The programs here link libsox_ng.la. With a static libsox only, they also
# need the libraries of the formats built into it, which src/ links into sox
# alone (configure.ac, LIBSOX_FMT_LIBS).
TEST_LIBSOX = $(top_builddir)/src/libsox_ng.la
if STATIC_LIBSOX_ONLY
TEST_LIBSOX += @LIBSOX_FMT_LIBS@
endif
wav_size_state_test_SOURCES = wav-size-state.c
wav_size_state_test_CPPFLAGS = -I$(top_srcdir)/src

CLEANFILES = samples$(EXEEXT) samples.o

samples$(EXEEXT): $(srcdir)/samples.c
	$(CC) -o samples$(EXEEXT) $(srcdir)/samples.c

# Legacy BUG/CVE tests write output into their working directories.  A
# source-tree invocation fails with immutable/VPATH sources.  Stage fixture
# copies under the build directory so all cases execute with writable scratch
# space, while references such as ../../src/monkey.wav still resolve.
check-am: samples$(EXEEXT) wav_size_state_test$(EXEEXT)
	python3 '$(abs_srcdir)/run_check_staged.py' \
	  --source-test '$(abs_srcdir)' \
	  --source-monkey '$(abs_top_srcdir)/src/monkey.wav' \
	  --build-test '$(abs_builddir)' \
	  --sox '$(abs_top_builddir)/src/sox$(EXEEXT)' \
	  --samples '$(abs_builddir)/samples$(EXEEXT)' \
	  --wav-size-state-test '$(abs_builddir)/wav_size_state_test$(EXEEXT)'

dist-hook:
	rm -f $(distdir)/samples$(EXEEXT) $(distdir)/samples.o
	rm -rf $(distdir)/.deps
	rm -f $(distdir)/Makefile $(distdir)/*.o
	cd $(distdir) && rm -f $(EXTRA_PROGRAMS)

# P00 independent DSD test probe: check-dsd builds it explicitly.
# Register it as an optional program so Automake does not generate a second
# check-am recipe; retain the existing wav_size_state_test registration.
# The probe links the configured libtool library instead of guessing codecs.
EXTRA_PROGRAMS += dsd_test_io
dsd_test_io_SOURCES = ../tests/dsd/native/test_io.c
dsd_test_io_CPPFLAGS = -I$(top_srcdir)/src
dsd_test_io_LDADD = $(TEST_LIBSOX)

# P01 unit tests exercise the actual private writer, with failing I/O wrappers.
EXTRA_PROGRAMS += dsd_test_dff_writer
dsd_test_dff_writer_SOURCES = ../tests/dsd/native/test_dff_writer.c
dsd_test_dff_writer_CPPFLAGS = -I$(top_srcdir)/src
dsd_test_dff_writer_LDADD = $(TEST_LIBSOX)

# P02 direct effect contract probe, including zero-capacity backpressure.
EXTRA_PROGRAMS += dsd_test_dop_capacity
dsd_test_dop_capacity_SOURCES = ../tests/dsd/native/test_dop_capacity.c
dsd_test_dop_capacity_CPPFLAGS = -I$(top_srcdir)/src
dsd_test_dop_capacity_LDADD = $(TEST_LIBSOX)

# P03 public seek contract probe: build on demand, not part of check_PROGRAMS.
EXTRA_PROGRAMS += dsd_test_seek_contract
dsd_test_seek_contract_SOURCES = ../tests/dsd/native/test_seek_contract.c
dsd_test_seek_contract_CPPFLAGS = -I$(top_srcdir)/src
dsd_test_seek_contract_LDADD = $(TEST_LIBSOX)

# P04 layout API contract probe, built by check-dsd without redefining check-am.
EXTRA_PROGRAMS += dsd_test_layout
dsd_test_layout_SOURCES = ../tests/dsd/native/test_layout.c
dsd_test_layout_CPPFLAGS = -I$(top_srcdir)/src
dsd_test_layout_LDADD = $(TEST_LIBSOX)

# P05 numeric and domain state-machine probe, built only by check-dsd.
EXTRA_PROGRAMS += dsd_test_plan
dsd_test_plan_SOURCES = ../tests/dsd/native/test_plan.c
dsd_test_plan_CPPFLAGS = -I$(top_srcdir)/src
dsd_test_plan_LDADD = $(TEST_LIBSOX)

# P06 private intermediate scalar decoder; opt-in test binary, not check-am.
EXTRA_PROGRAMS += dsd_test_decode
dsd_test_decode_SOURCES = ../tests/dsd/native/test_decode.c
dsd_test_decode_CPPFLAGS = -I$(top_srcdir)/src
dsd_test_decode_LDADD = $(TEST_LIBSOX)

# Include production decoder source with deterministic calloc failure injection.
EXTRA_PROGRAMS += dsd_test_decode_faults
dsd_test_decode_faults_SOURCES = ../tests/dsd/native/test_decode_faults.c
dsd_test_decode_faults_CPPFLAGS = -I$(top_srcdir)/src
dsd_test_decode_faults_LDADD = $(TEST_LIBSOX)

# lut FIR tier: lock-step equivalence with the scalar oracle, chunking and
# packed parity, tail-kernel invariance, policy and allocation cleanup.
EXTRA_PROGRAMS += dsd_test_lut
dsd_test_lut_SOURCES = ../tests/dsd/native/test_lut.c
dsd_test_lut_CPPFLAGS = -I$(top_srcdir)/src
dsd_test_lut_LDADD = $(TEST_LIBSOX)

# Edge predictor: its vector kernels (AVX2, AVX-512F, Advanced SIMD) are
# bit-identical to the scalar code.
EXTRA_PROGRAMS += dsd_test_edge
dsd_test_edge_SOURCES = ../tests/dsd/native/test_edge.c
dsd_test_edge_CPPFLAGS = -I$(top_srcdir)/src
dsd_test_edge_LDADD = $(TEST_LIBSOX)

# Edge continuation: idle-cycle contract of the private front end (every FIR
# tier) and of the public decoder; receipts compare two builds.
EXTRA_PROGRAMS += dsd_test_p40_edges
dsd_test_p40_edges_SOURCES = ../tests/dsd/native/test_p40_edges.c
dsd_test_p40_edges_CPPFLAGS = -I$(top_srcdir)/src
dsd_test_p40_edges_LDADD = $(TEST_LIBSOX)
EXTRA_PROGRAMS += dsd_test_p40_public_edges
dsd_test_p40_public_edges_SOURCES = ../tests/dsd/native/test_p40_public_edges.c
dsd_test_p40_public_edges_CPPFLAGS = -I$(top_srcdir)/src
dsd_test_p40_public_edges_LDADD = $(TEST_LIBSOX)

# P07 final SRC + public binary64 decoder contract (opt-in, not generic).
EXTRA_PROGRAMS += dsd_test_p07
dsd_test_p07_SOURCES = ../tests/dsd/native/test_p07.c
dsd_test_p07_CPPFLAGS = -I$(top_srcdir)/src
dsd_test_p07_LDADD = $(TEST_LIBSOX)

# P07 double SRC numerical exporter for an independent SciPy windowed-sinc test.
EXTRA_PROGRAMS += dsd_test_p07_reference
dsd_test_p07_reference_SOURCES = ../tests/dsd/native/test_p07_reference.c
dsd_test_p07_reference_CPPFLAGS = -I$(top_srcdir)/src
dsd_test_p07_reference_LDADD = $(TEST_LIBSOX)

# P15 source-bound stage coefficients/clock dump (test-only; no production API).
EXTRA_PROGRAMS += dsd_test_p15_src_stage_export
dsd_test_p15_src_stage_export_SOURCES = ../tests/dsd/native/test_p15_src_stage_export.c
dsd_test_p15_src_stage_export_CPPFLAGS = -I$(top_srcdir)/src
dsd_test_p15_src_stage_export_LDADD = $(TEST_LIBSOX)

# P09 strict profile registry and independent coefficient-bit oracle.
EXTRA_PROGRAMS += dsd_test_p09
dsd_test_p09_SOURCES = ../tests/dsd/native/test_p09.c ../src/sdm.c
dsd_test_p09_CPPFLAGS = -I$(top_srcdir)/src
dsd_test_p09_LDADD = $(TEST_LIBSOX)

# P10 private candidate renderer and streaming/overload contracts.
EXTRA_PROGRAMS += dsd_test_p10
# Compile the unmodified private SDM implementation into this uninstalled
# test executable. Those symbols are deliberately hidden from the shared
# libsox_ng ABI, while this test needs to call them directly. This works
# with shared-only, static-only and combined builds without exporting SDM.
dsd_test_p10_SOURCES = ../tests/dsd/native/test_p10.c ../src/sdm.c
dsd_test_p10_CPPFLAGS = -I$(top_srcdir)/src
dsd_test_p10_LDADD = $(TEST_LIBSOX)

# Test-only host ISA inventory. Uses production CPUID/XCR0 selection; does not
# execute any SIMD instruction while discovering runnable tiers.
EXTRA_PROGRAMS += dsd_test_host_isa
dsd_test_host_isa_SOURCES = ../tests/dsd/native/test_host_isa.c
dsd_test_host_isa_CPPFLAGS = -I$(top_srcdir)/src
dsd_test_host_isa_LDADD = $(TEST_LIBSOX)

# P11 executable mocked CPUID and real per-ISA FIR/SDM contract tests.
# Rate-aware auto dispatch and scalar-bitwise equivalence regression.
EXTRA_PROGRAMS += dsd_test_sdm_auto
dsd_test_sdm_auto_SOURCES = ../tests/dsd/native/test_sdm_auto.c ../src/sdm.c
dsd_test_sdm_auto_CPPFLAGS = -I$(top_srcdir)/src
dsd_test_sdm_auto_LDADD = $(TEST_LIBSOX)

EXTRA_PROGRAMS += dsd_test_p11
dsd_test_p11_SOURCES = ../tests/dsd/native/test_p11.c ../src/sdm.c
dsd_test_p11_CPPFLAGS = -I$(top_srcdir)/src
dsd_test_p11_LDADD = $(TEST_LIBSOX)

# Explicit, uninstalled qualification CLI. Never substitutes for the
# production binary or its fail-closed certificate. It replaces two entry
# points of pcmdsd.c (p10_candidate_cli.c, p10_pcmdsd_production.c) and links
# libsox_ng statically where a static libsox is built, so that any linker can
# build it. With a shared-only libsox it relies on symbol interposition (ELF);
# where that is not available (Mach-O) it refuses to run. The copy of
# pcmdsd.c calls a private copy of sdm.c (p10_sdm_private.c): a shared libsox
# does not export sdm_*, and everything else keeps libsox's own sdm.c.
EXTRA_PROGRAMS += sox_p10_candidate
sox_p10_candidate_SOURCES = ../src/sox_ng.c ../tests/dsd/native/p10_candidate_cli.c \
  ../tests/dsd/native/p10_pcmdsd_production.c ../tests/dsd/native/p10_sdm_private.c \
  ../tests/dsd/native/p10_sdm_private.h
sox_p10_candidate_CPPFLAGS = -I$(top_srcdir)/src
sox_p10_candidate_LDFLAGS = -static
sox_p10_candidate_LDADD = $(TEST_LIBSOX)

# P12 protected-page exact FIR span validation (POSIX; clean UNRUN elsewhere).
EXTRA_PROGRAMS += dsd_test_p12_bounds
dsd_test_p12_bounds_SOURCES = ../tests/dsd/native/test_p12_bounds.c
dsd_test_p12_bounds_CPPFLAGS = -I$(top_srcdir)/src
dsd_test_p12_bounds_LDADD = $(TEST_LIBSOX)

# P13 masked AVX-512F exact-span FIR and eight-coordinate SDM executable gate.
EXTRA_PROGRAMS += dsd_test_p13
dsd_test_p13_SOURCES = ../tests/dsd/native/test_p13.c ../src/sdm.c
dsd_test_p13_CPPFLAGS = -I$(top_srcdir)/src
dsd_test_p13_LDADD = $(TEST_LIBSOX)

# P14 native-bit invariant and fifth-order SOS numerical probe.
EXTRA_PROGRAMS += dsd_test_p14
dsd_test_p14_SOURCES = ../tests/dsd/native/test_p14.c
dsd_test_p14_CPPFLAGS = -I$(top_srcdir)/src
dsd_test_p14_LDADD = $(TEST_LIBSOX)

# Optional investigation executable: -pg at LINK only. Optimized production
# objects are not instrumented; gprof -Q reads samples without call counts.
# Requires a GNU-compatible profiling toolchain. Not part of the release build.
EXTRA_PROGRAMS += sox_dsd_profile
sox_dsd_profile_SOURCES = ../src/sox_ng.c
sox_dsd_profile_CPPFLAGS = -I$(top_srcdir)/src
sox_dsd_profile_LDFLAGS = -pg
sox_dsd_profile_LDADD = $(TEST_LIBSOX)

# Fixed-order production half-band and public streaming/count regression.
EXTRA_PROGRAMS += dsd_test_decode_optimization
dsd_test_decode_optimization_SOURCES = ../tests/dsd/native/test_decode_optimization.c
dsd_test_decode_optimization_CPPFLAGS = -I$(top_srcdir)/src -DDSD_OPTIMIZATION=1
dsd_test_decode_optimization_LDADD = $(TEST_LIBSOX)

# P15 independent numerical matrix: production public F64 output exporter.
# Qualification-only; no executable reference mathematics in this C probe.
EXTRA_PROGRAMS += dsd_test_p15_instrument
dsd_test_p15_instrument_SOURCES = ../tests/dsd/native/test_p15_instrument.c
dsd_test_p15_instrument_CPPFLAGS = -I$(top_srcdir)/src
dsd_test_p15_instrument_LDADD = $(TEST_LIBSOX)

# P17 private high-rate decimator/SDM candidate tests; no writer interface.
EXTRA_PROGRAMS += dsd_test_p17
dsd_test_p17_SOURCES = ../tests/dsd/native/test_p17.c ../src/sdm.c
dsd_test_p17_CPPFLAGS = -I$(top_srcdir)/src
dsd_test_p17_LDADD = $(TEST_LIBSOX)

# P16 optional borrowed packed reader and same-FIR finite parity matrix.
EXTRA_PROGRAMS += dsd_test_p16
dsd_test_p16_SOURCES = ../tests/dsd/native/test_p16.c
dsd_test_p16_CPPFLAGS = -I$(top_srcdir)/src
dsd_test_p16_LDADD = $(TEST_LIBSOX)

# P18 capability-matrix and checked uint64 accounting, high rates disabled.
EXTRA_PROGRAMS += dsd_test_p18
dsd_test_p18_SOURCES = ../tests/dsd/native/test_p18.c
dsd_test_p18_CPPFLAGS = -I$(top_srcdir)/src
dsd_test_p18_LDADD = $(TEST_LIBSOX)

# P17 qualification-only full-file DSF probe; production read gate stays shut.
EXTRA_PROGRAMS += dsd_test_p17_dsf
dsd_test_p17_dsf_SOURCES = ../tests/dsd/native/p17_dsf_probe.c
dsd_test_p17_dsf_CPPFLAGS = -I$(top_srcdir)/src
dsd_test_p17_dsf_LDADD = $(TEST_LIBSOX)
