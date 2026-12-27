# In a fully static SoX build, codec dependencies are linked on executable
# targets rather than embedded in the libtool archive (optional-fmts.am).
# Every private probe linking that archive needs the same FLAC library when
# built-in FLAC is selected; shared builds carry their own dynamic imports.
if STATIC_LIBSOX_ONLY
if STATIC_FLAC
PCM64_STATIC_FLAC_TEST_LIBS = @FLAC_LIBS@
endif
endif

EXTRA_DIST = samples.c run_check_staged.py \
  BUG-libsndfile-float-level/README \
  BUG-libsndfile-float-level/run \
  BUG-libsndfile-float-level/sox-f32-minus20.caf \
  BUG-libsndfile-float-level/sox-f32-minus20.w64 \
  BUG-libsndfile-float-level/sox-f64-minus20.caf \
  BUG-libsndfile-float-level/sox-f64-minus20.w64

EXTRA_PROGRAMS = wav_size_state_test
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

# P00 independent DSD test probe: check-dsd builds it explicitly.
# Register it as an optional program so Automake does not generate a second
# check-am recipe; retain the existing wav_size_state_test registration.
# The probe links the configured libtool library instead of guessing codecs.
EXTRA_PROGRAMS += dsd_test_io
dsd_test_io_SOURCES = ../tests/dsd/test_io.c
dsd_test_io_CPPFLAGS = -I$(top_srcdir)/src
dsd_test_io_LDADD = $(top_builddir)/src/libsox_ng.la $(PCM64_STATIC_FLAC_TEST_LIBS)

# P01 unit tests exercise the actual private writer, with failing I/O wrappers.
EXTRA_PROGRAMS += dsd_test_dff_writer
dsd_test_dff_writer_SOURCES = ../tests/dsd/test_dff_writer.c
dsd_test_dff_writer_CPPFLAGS = -I$(top_srcdir)/src
dsd_test_dff_writer_LDADD = $(top_builddir)/src/libsox_ng.la $(PCM64_STATIC_FLAC_TEST_LIBS)

# P02 direct effect contract probe, including zero-capacity backpressure.
EXTRA_PROGRAMS += dsd_test_dop_capacity
dsd_test_dop_capacity_SOURCES = ../tests/dsd/test_dop_capacity.c
dsd_test_dop_capacity_CPPFLAGS = -I$(top_srcdir)/src
dsd_test_dop_capacity_LDADD = $(top_builddir)/src/libsox_ng.la $(PCM64_STATIC_FLAC_TEST_LIBS)

# P03 public seek contract probe: build on demand, not part of check_PROGRAMS.
EXTRA_PROGRAMS += dsd_test_seek_contract
dsd_test_seek_contract_SOURCES = ../tests/dsd/test_seek_contract.c
dsd_test_seek_contract_CPPFLAGS = -I$(top_srcdir)/src
dsd_test_seek_contract_LDADD = $(top_builddir)/src/libsox_ng.la $(PCM64_STATIC_FLAC_TEST_LIBS)

# P04 layout API contract probe, built by check-dsd without redefining check-am.
EXTRA_PROGRAMS += dsd_test_layout
dsd_test_layout_SOURCES = ../tests/dsd/test_layout.c
dsd_test_layout_CPPFLAGS = -I$(top_srcdir)/src
dsd_test_layout_LDADD = $(top_builddir)/src/libsox_ng.la $(PCM64_STATIC_FLAC_TEST_LIBS)

# P05 numeric and domain state-machine probe, built only by check-dsd.
EXTRA_PROGRAMS += dsd_test_plan
dsd_test_plan_SOURCES = ../tests/dsd/test_plan.c
dsd_test_plan_CPPFLAGS = -I$(top_srcdir)/src
dsd_test_plan_LDADD = $(top_builddir)/src/libsox_ng.la $(PCM64_STATIC_FLAC_TEST_LIBS)

# P06 private intermediate scalar decoder; opt-in test binary, not check-am.
EXTRA_PROGRAMS += dsd_test_decode
dsd_test_decode_SOURCES = ../tests/dsd/test_decode.c
dsd_test_decode_CPPFLAGS = -I$(top_srcdir)/src
dsd_test_decode_LDADD = $(top_builddir)/src/libsox_ng.la $(PCM64_STATIC_FLAC_TEST_LIBS)

# Edge predictor: AVX2 inner loops bit-identical to the scalar code; opt-in.
EXTRA_PROGRAMS += dsd_test_edge
dsd_test_edge_SOURCES = ../tests/dsd/test_edge.c
dsd_test_edge_CPPFLAGS = -I$(top_srcdir)/src
dsd_test_edge_LDADD = $(top_builddir)/src/libsox_ng.la $(PCM64_STATIC_FLAC_TEST_LIBS)

# Include production decoder source with deterministic calloc failure injection.
EXTRA_PROGRAMS += dsd_test_decode_faults
dsd_test_decode_faults_SOURCES = ../tests/dsd/test_decode_faults.c
dsd_test_decode_faults_CPPFLAGS = -I$(top_srcdir)/src
dsd_test_decode_faults_LDADD = $(top_builddir)/src/libsox_ng.la $(PCM64_STATIC_FLAC_TEST_LIBS)

# P07 final SRC + public binary64 decoder contract (opt-in, not generic).
EXTRA_PROGRAMS += dsd_test_p07
dsd_test_p07_SOURCES = ../tests/dsd/test_p07.c
dsd_test_p07_CPPFLAGS = -I$(top_srcdir)/src
dsd_test_p07_LDADD = $(top_builddir)/src/libsox_ng.la $(PCM64_STATIC_FLAC_TEST_LIBS)

# P07 double SRC numerical exporter for an independent SciPy windowed-sinc test.
EXTRA_PROGRAMS += dsd_test_p07_reference
dsd_test_p07_reference_SOURCES = ../tests/dsd/test_p07_reference.c
dsd_test_p07_reference_CPPFLAGS = -I$(top_srcdir)/src
dsd_test_p07_reference_LDADD = $(top_builddir)/src/libsox_ng.la $(PCM64_STATIC_FLAC_TEST_LIBS)

EXTRA_PROGRAMS += dsd_test_fft_cache_init
dsd_test_fft_cache_init_SOURCES = ../tests/dsd/test_fft_cache_init.c
dsd_test_fft_cache_init_CPPFLAGS = -I$(top_srcdir)/src
dsd_test_fft_cache_init_LDADD = $(top_builddir)/src/libsox_ng.la $(PCM64_STATIC_FLAC_TEST_LIBS)

# P15 source-bound stage coefficients/clock dump (test-only; no production API).
EXTRA_PROGRAMS += dsd_test_p15_src_stage_export
dsd_test_p15_src_stage_export_SOURCES = ../tests/dsd/test_p15_src_stage_export.c
dsd_test_p15_src_stage_export_CPPFLAGS = -I$(top_srcdir)/src
dsd_test_p15_src_stage_export_LDADD = $(top_builddir)/src/libsox_ng.la $(PCM64_STATIC_FLAC_TEST_LIBS)

# P09 strict profile registry and independent coefficient-bit oracle.
EXTRA_PROGRAMS += dsd_test_p09
dsd_test_p09_SOURCES = ../tests/dsd/test_p09.c ../src/sdm.c
dsd_test_p09_CPPFLAGS = -I$(top_srcdir)/src
dsd_test_p09_LDADD = $(top_builddir)/src/libsox_ng.la $(PCM64_STATIC_FLAC_TEST_LIBS)

# P10 private candidate renderer and streaming/overload contracts.
EXTRA_PROGRAMS += dsd_test_p10
# Compile the unmodified private SDM implementation into this uninstalled
# test executable. Those symbols are deliberately hidden from the shared
# libsox_ng ABI, while this test needs to call them directly. This works
# with shared-only, static-only and combined builds without exporting SDM.
dsd_test_p10_SOURCES = ../tests/dsd/test_p10.c ../src/sdm.c
dsd_test_p10_CPPFLAGS = -I$(top_srcdir)/src
dsd_test_p10_LDADD = $(top_builddir)/src/libsox_ng.la $(PCM64_STATIC_FLAC_TEST_LIBS)

# Test-only host ISA inventory. Uses production CPUID/XCR0 selection; does not
# execute any SIMD instruction while discovering runnable tiers.
EXTRA_PROGRAMS += dsd_test_host_isa
dsd_test_host_isa_SOURCES = ../tests/dsd/test_host_isa.c
dsd_test_host_isa_CPPFLAGS = -I$(top_srcdir)/src
dsd_test_host_isa_LDADD = $(top_builddir)/src/libsox_ng.la $(PCM64_STATIC_FLAC_TEST_LIBS)

# P11 executable mocked CPUID and real per-ISA FIR/SDM contract tests.
# Rate-aware auto dispatch and scalar-bitwise equivalence regression.
EXTRA_PROGRAMS += dsd_test_sdm_auto
dsd_test_sdm_auto_SOURCES = ../tests/dsd/test_sdm_auto.c ../src/sdm.c
dsd_test_sdm_auto_CPPFLAGS = -I$(top_srcdir)/src
dsd_test_sdm_auto_LDADD = $(top_builddir)/src/libsox_ng.la $(PCM64_STATIC_FLAC_TEST_LIBS)

EXTRA_PROGRAMS += dsd_test_p11
dsd_test_p11_SOURCES = ../tests/dsd/test_p11.c ../src/sdm.c
dsd_test_p11_CPPFLAGS = -I$(top_srcdir)/src
dsd_test_p11_LDADD = $(top_builddir)/src/libsox_ng.la $(PCM64_STATIC_FLAC_TEST_LIBS)

# Explicit, uninstalled qualification CLI, supported on GNU-linker hosts.
# Never substitutes for the production binary or its fail-closed certificate.
EXTRA_PROGRAMS += sox_p10_candidate
sox_p10_candidate_SOURCES = ../src/sox_ng.c ../src/coremath/exp10.c ../tests/dsd/p10_candidate_cli.c
sox_p10_candidate_CPPFLAGS = -I$(top_srcdir)/src
sox_p10_candidate_LDFLAGS = -Wl,--wrap=lsx_pcmdsd_qualified -Wl,--wrap=lsx_pcmdsd_start
sox_p10_candidate_LDADD = $(top_builddir)/src/libsox_ng.la $(PCM64_STATIC_FLAC_TEST_LIBS)

# P12 protected-page exact FIR span validation (POSIX; clean UNRUN elsewhere).
EXTRA_PROGRAMS += dsd_test_p12_bounds
dsd_test_p12_bounds_SOURCES = ../tests/dsd/test_p12_bounds.c
dsd_test_p12_bounds_CPPFLAGS = -I$(top_srcdir)/src
dsd_test_p12_bounds_LDADD = $(top_builddir)/src/libsox_ng.la $(PCM64_STATIC_FLAC_TEST_LIBS)

# P13 masked AVX-512F exact-span FIR and eight-coordinate SDM executable gate.
EXTRA_PROGRAMS += dsd_test_p13
dsd_test_p13_SOURCES = ../tests/dsd/test_p13.c ../src/sdm.c
dsd_test_p13_CPPFLAGS = -I$(top_srcdir)/src
dsd_test_p13_LDADD = $(top_builddir)/src/libsox_ng.la $(PCM64_STATIC_FLAC_TEST_LIBS)

# P14 native-bit invariant and fifth-order SOS numerical probe.
EXTRA_PROGRAMS += dsd_test_p14
dsd_test_p14_SOURCES = ../tests/dsd/test_p14.c
dsd_test_p14_CPPFLAGS = -I$(top_srcdir)/src
dsd_test_p14_LDADD = $(top_builddir)/src/libsox_ng.la $(PCM64_STATIC_FLAC_TEST_LIBS)

# Optional investigation executable: -pg at LINK only. Optimized production
# objects are not instrumented; gprof -Q reads samples without call counts.
# Requires a GNU-compatible profiling toolchain. Not part of the release build.
EXTRA_PROGRAMS += sox_dsd_profile
sox_dsd_profile_SOURCES = ../src/sox_ng.c ../src/coremath/exp10.c
sox_dsd_profile_CPPFLAGS = -I$(top_srcdir)/src
sox_dsd_profile_LDFLAGS = -pg
sox_dsd_profile_LDADD = $(top_builddir)/src/libsox_ng.la $(PCM64_STATIC_FLAC_TEST_LIBS)

# Fixed-order production half-band and public streaming/count regression.
EXTRA_PROGRAMS += dsd_test_decode_optimization
dsd_test_decode_optimization_SOURCES = ../tests/dsd/test_decode_optimization.c
dsd_test_decode_optimization_CPPFLAGS = -I$(top_srcdir)/src -DDSD_OPTIMIZATION=1
dsd_test_decode_optimization_LDADD = $(top_builddir)/src/libsox_ng.la $(PCM64_STATIC_FLAC_TEST_LIBS)

# P15 independent numerical matrix: production public F64 output exporter.
# Qualification-only; no executable reference mathematics in this C probe.
EXTRA_PROGRAMS += dsd_test_p15_instrument
dsd_test_p15_instrument_SOURCES = ../tests/dsd/test_p15_instrument.c
dsd_test_p15_instrument_CPPFLAGS = -I$(top_srcdir)/src
dsd_test_p15_instrument_LDADD = $(top_builddir)/src/libsox_ng.la $(PCM64_STATIC_FLAC_TEST_LIBS)

# P17 private high-rate decimator/SDM candidate tests; no writer interface.
EXTRA_PROGRAMS += dsd_test_p17
dsd_test_p17_SOURCES = ../tests/dsd/test_p17.c ../src/sdm.c
dsd_test_p17_CPPFLAGS = -I$(top_srcdir)/src
dsd_test_p17_LDADD = $(top_builddir)/src/libsox_ng.la $(PCM64_STATIC_FLAC_TEST_LIBS)

# P16 optional borrowed packed reader and same-FIR finite parity matrix.
EXTRA_PROGRAMS += dsd_test_p16
dsd_test_p16_SOURCES = ../tests/dsd/test_p16.c
dsd_test_p16_CPPFLAGS = -I$(top_srcdir)/src
dsd_test_p16_LDADD = $(top_builddir)/src/libsox_ng.la $(PCM64_STATIC_FLAC_TEST_LIBS)

# P18 capability-matrix and checked uint64 accounting, high rates disabled.
EXTRA_PROGRAMS += dsd_test_p18
dsd_test_p18_SOURCES = ../tests/dsd/test_p18.c
dsd_test_p18_CPPFLAGS = -I$(top_srcdir)/src
dsd_test_p18_LDADD = $(top_builddir)/src/libsox_ng.la $(PCM64_STATIC_FLAC_TEST_LIBS)

# P17 qualification-only full-file DSF probe; production read gate stays shut.
EXTRA_PROGRAMS += dsd_test_p17_dsf
dsd_test_p17_dsf_SOURCES = ../tests/dsd/p17_dsf_probe.c
dsd_test_p17_dsf_CPPFLAGS = -I$(top_srcdir)/src
dsd_test_p17_dsf_LDADD = $(top_builddir)/src/libsox_ng.la $(PCM64_STATIC_FLAC_TEST_LIBS)

# Phase 01 private binary64 contract/quantizer/fenv probe. Keep this uninstalled
# and compile the same PCM implementation used by the production library,
# without exposing the private symbols as part of an installed ABI.
EXTRA_PROGRAMS += pcm64_probe
pcm64_probe_SOURCES = ../tests/pcm64/pcm64_probe.c ../src/pcm_f64.c
pcm64_probe_CPPFLAGS = -I$(top_srcdir)/src -I$(top_builddir)/src
pcm64_probe_CFLAGS = $(WARN_CFLAGS) $(PCM_F64_STRICT_CFLAGS)

# Phase 05A: production coordinator and numerical sources without SoX int32.
EXTRA_PROGRAMS += pcm64_coordinator_probe
pcm64_coordinator_probe_SOURCES = ../tests/pcm64/coordinator_probe.c ../src/dsd_f64.c ../src/pcm_f64.c
pcm64_coordinator_probe_CPPFLAGS = -I$(top_srcdir)/src -I$(top_builddir)/src
pcm64_coordinator_probe_CFLAGS = $(WARN_CFLAGS) $(PCM_F64_STRICT_CFLAGS)
# The Phase06A coordinator now includes the live composite encoder; retain
# direct compilation of the Phase05A path and link its private DSP dependencies.
pcm64_coordinator_probe_LDADD = $(top_builddir)/src/libsox_ng.la $(PCM64_STATIC_FLAC_TEST_LIBS)

# Phase 02A, private only. Link actual compiled WAV handler through libSoX.
EXTRA_PROGRAMS += pcm64_wav_probe
pcm64_wav_probe_SOURCES = ../tests/pcm64/wav_io_probe.c ../src/pcm_f64.c
pcm64_wav_probe_CPPFLAGS = -I$(top_srcdir)/src -I$(top_builddir)/src
pcm64_wav_probe_CFLAGS = $(WARN_CFLAGS) $(PCM_F64_STRICT_CFLAGS)
pcm64_wav_probe_LDADD = $(top_builddir)/src/libsox_ng.la $(PCM64_STATIC_FLAC_TEST_LIBS)

# Phase 02B: private built-in FLAC read adapter. Also builds without FLAC.
EXTRA_PROGRAMS += pcm64_flac_probe
pcm64_flac_probe_SOURCES = ../tests/pcm64/flac_io_probe.c ../src/pcm_f64.c
pcm64_flac_probe_CPPFLAGS = -I$(top_srcdir)/src -I$(top_builddir)/src
pcm64_flac_probe_CFLAGS = $(WARN_CFLAGS) $(PCM_F64_STRICT_CFLAGS)
pcm64_flac_probe_LDADD = $(top_builddir)/src/libsox_ng.la $(PCM64_STATIC_FLAC_TEST_LIBS)

# Phase 05B independent public-API bit-word oracle; never linked into SoX.
EXTRA_PROGRAMS += pcm64_decode_api_oracle
pcm64_decode_api_oracle_SOURCES = ../tests/pcm64/decode/api_oracle.c
pcm64_decode_api_oracle_CPPFLAGS = -I$(top_srcdir)/src
pcm64_decode_api_oracle_LDADD = $(top_builddir)/src/libsox_ng.la $(PCM64_STATIC_FLAC_TEST_LIBS)

# Phase 06A exact composite, admitted-double and bitstream oracle.
EXTRA_PROGRAMS += pcm64_encode_probe
pcm64_encode_probe_SOURCES = ../tests/pcm64/encode_probe.c
pcm64_encode_probe_CPPFLAGS = -I$(top_srcdir)/src
pcm64_encode_probe_LDADD = $(top_builddir)/src/libsox_ng.la $(PCM64_STATIC_FLAC_TEST_LIBS)

# Phase 06B production coordinator, varying native/PCM/DSD capacities.
EXTRA_PROGRAMS += pcm64_transcode_probe
pcm64_transcode_probe_SOURCES = ../tests/pcm64/transcode_probe.c
pcm64_transcode_probe_CPPFLAGS = -I$(top_srcdir)/src
pcm64_transcode_probe_LDADD = $(top_builddir)/src/libsox_ng.la $(PCM64_STATIC_FLAC_TEST_LIBS)

# Phase 07 production peak-only frontend and exact replay stage oracle.
EXTRA_PROGRAMS += pcm64_headroom_probe
pcm64_headroom_probe_SOURCES = ../tests/pcm64/headroom_probe.c
pcm64_headroom_probe_CPPFLAGS = -I$(top_srcdir)/src
pcm64_headroom_probe_LDADD = $(top_builddir)/src/libsox_ng.la $(PCM64_STATIC_FLAC_TEST_LIBS)

# Phase 08 reference: existing read-only composite observer, not a new DSP API.
EXTRA_PROGRAMS += pcm64_cascade_probe
pcm64_cascade_probe_SOURCES = ../tests/pcm64/qualification/cascade_probe.c
pcm64_cascade_probe_CPPFLAGS = -I$(top_srcdir)/src
pcm64_cascade_probe_LDADD = $(top_builddir)/src/libsox_ng.la $(PCM64_STATIC_FLAC_TEST_LIBS)


# The native donor probes use the production archive, including its ledger.
# In static-only builds, built-in format dependencies are on the executable
# link line (src/optional-fmts.am), not on the libtool archive.
SDM_NATIVE_STATIC_FORMAT_LIBS =
if STATIC_LIBSOX_ONLY
if STATIC_ALSA
SDM_NATIVE_STATIC_FORMAT_LIBS += @ALSA_LIBS@
endif
if STATIC_AMRNB
SDM_NATIVE_STATIC_FORMAT_LIBS += @AMRNB_LIBS@
endif
if STATIC_AMRWB
SDM_NATIVE_STATIC_FORMAT_LIBS += @AMRWB_LIBS@
endif
if STATIC_AO
SDM_NATIVE_STATIC_FORMAT_LIBS += @AO_LIBS@
endif
if STATIC_COREAUDIO
SDM_NATIVE_STATIC_FORMAT_LIBS += @COREAUDIO_LIBS@
endif
if STATIC_FLAC
SDM_NATIVE_STATIC_FORMAT_LIBS += @FLAC_LIBS@
endif
if STATIC_GSM
SDM_NATIVE_STATIC_FORMAT_LIBS += @GSM_LIBS@
endif
if STATIC_LPC10
SDM_NATIVE_STATIC_FORMAT_LIBS += @LPC10_LIBS@
endif
if STATIC_MP3
SDM_NATIVE_STATIC_FORMAT_LIBS += @MP3_LIBS@
endif
if STATIC_OPUS
SDM_NATIVE_STATIC_FORMAT_LIBS += @OPUS_LIBS@
endif
if STATIC_OSS
SDM_NATIVE_STATIC_FORMAT_LIBS += @OSS_LIBS@
endif
if STATIC_PULSEAUDIO
SDM_NATIVE_STATIC_FORMAT_LIBS += @PULSEAUDIO_LIBS@
endif
if STATIC_WAVEAUDIO
SDM_NATIVE_STATIC_FORMAT_LIBS += @WAVEAUDIO_LIBS@
endif
if STATIC_SNDIO
SDM_NATIVE_STATIC_FORMAT_LIBS += @SNDIO_LIBS@
endif
if STATIC_SUN_AUDIO
SDM_NATIVE_STATIC_FORMAT_LIBS += @SUN_AUDIO_LIBS@
endif
if STATIC_OGG_VORBIS
SDM_NATIVE_STATIC_FORMAT_LIBS += @OGG_VORBIS_LIBS@
endif
if STATIC_WAVPACK
SDM_NATIVE_STATIC_FORMAT_LIBS += @WAVPACK_LIBS@
endif
if STATIC_SNDFILE
SDM_NATIVE_STATIC_FORMAT_LIBS += @SNDFILE_LIBS@
endif
endif

# Private native streaming qualification, linked against production objects.
EXTRA_PROGRAMS += dsd_test_sdm12_native
dsd_test_sdm12_native_SOURCES = ../tests/dsd/test_sdm12_native.c
dsd_test_sdm12_native_CPPFLAGS = -I$(top_srcdir)/src
dsd_test_sdm12_native_LDADD = $(top_builddir)/src/libsox_ng.la $(SDM_NATIVE_STATIC_FORMAT_LIBS) -lm

EXTRA_PROGRAMS += dsd_test_sdm12_start_failure
dsd_test_sdm12_start_failure_SOURCES = ../tests/dsd/test_sdm12_start_failure.c
dsd_test_sdm12_start_failure_CPPFLAGS = -I$(top_srcdir)/src
dsd_test_sdm12_start_failure_LDADD = $(top_builddir)/src/libsox_ng.la $(PCM64_STATIC_FLAC_TEST_LIBS)

if HAVE_SDM12_FULL
# Target timing diagnostic with actual pthread call latency instrumentation.
EXTRA_PROGRAMS += dsd_test_sdm12_worker_cost
dsd_test_sdm12_worker_cost_SOURCES = ../tests/dsd/test_sdm12_worker_cost.c
dsd_test_sdm12_worker_cost_CPPFLAGS = -I$(top_srcdir)/src
dsd_test_sdm12_worker_cost_LDFLAGS = -Wl,--wrap=pthread_create,--wrap=pthread_join,--wrap=pthread_attr_init,--wrap=pthread_attr_setaffinity_np,--wrap=pthread_attr_destroy
dsd_test_sdm12_worker_cost_LDADD = $(dsd_test_sdm12_native_LDADD)
endif

EXTRA_PROGRAMS += dsd_test_sdm10_native
dsd_test_sdm10_native_SOURCES = ../tests/dsd/test_sdm10_native.c
dsd_test_sdm10_native_CPPFLAGS = -I$(top_srcdir)/src
dsd_test_sdm10_native_LDADD = $(top_builddir)/src/libsox_ng.la $(PCM64_STATIC_FLAC_TEST_LIBS)

EXTRA_PROGRAMS += dsd_test_sdm7_native
dsd_test_sdm7_native_SOURCES = ../tests/dsd/test_sdm7_native.c
dsd_test_sdm7_native_CPPFLAGS = -I$(top_srcdir)/src
dsd_test_sdm7_native_CFLAGS = $(PCM_F64_STRICT_CFLAGS)
dsd_test_sdm7_native_LDADD = $(top_builddir)/src/libsox_ng.la $(SDM_NATIVE_STATIC_FORMAT_LIBS) -lm

EXTRA_PROGRAMS += dsd_test_sdm256_native
dsd_test_sdm256_native_SOURCES = ../tests/dsd/test_sdm256_native.c
dsd_test_sdm256_native_CPPFLAGS = -I$(top_srcdir)/src
dsd_test_sdm256_native_CFLAGS = $(PCM_F64_STRICT_CFLAGS)
dsd_test_sdm256_native_LDADD = $(top_builddir)/src/libsox_ng.la $(PCM64_STATIC_FLAC_TEST_LIBS) -lm

# Frozen reference is compiled only into this differential test executable.
EXTRA_PROGRAMS += dsd_test_sdm1024_native
dsd_test_sdm1024_native_SOURCES = ../tests/dsd/test_sdm1024_native.c
dsd_test_sdm1024_native_CPPFLAGS = -I$(top_srcdir)/src
dsd_test_sdm1024_native_CFLAGS = $(PCM_F64_STRICT_CFLAGS)
# The native oracle calls hidden private entry points, as the SDM-7 and
# SDM-12 oracles do. Link the very same configured convenience objects;
# do not export controller internals from a shared libsox_ng.
dsd_test_sdm1024_native_LDADD = $(top_builddir)/src/libsdm1024_dispatch.la $(top_builddir)/src/libsdm1024_portable.la
if HAVE_SDM7_X86
dsd_test_sdm1024_native_LDADD += $(top_builddir)/src/libsdm1024_avx.la $(top_builddir)/src/libsdm1024_avx2.la $(top_builddir)/src/libsdm1024_vl.la $(top_builddir)/src/libsdm1024_fma.la $(top_builddir)/src/libsdm1024_zmm.la
endif
if HAVE_SDM1024_NEON
dsd_test_sdm1024_native_LDADD += $(top_builddir)/src/libsdm1024_neon.la
endif
# The dispatcher also calls the export-filtered private FP guard. Reuse
# its already configured, strict production object rather than a test shim.
dsd_test_sdm1024_native_LDADD += $(top_builddir)/src/libsox_ng_la-pcm_f64.lo $(top_builddir)/src/libsox_ng.la $(PCM64_STATIC_FLAC_TEST_LIBS) -lm
EXTRA_DIST += ../tests/dsd/fixtures/sdm1024-oracle/sdm.h ../tests/dsd/fixtures/sdm1024-oracle/pair_ref.c
