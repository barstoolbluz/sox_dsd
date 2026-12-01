# SDM-12 R16 integration

Development profile `encode.sdm12.v1.dsd64`, alias `sdm12`. Existing default and low-level effects are unchanged. Controller `dfeb6e98b0c3` is selected for its lower ultrasonic residual of the two frozen banks. The owner approved the controller, unity SACD gain and three default speculative workers per channel on 2026-11-30. The profile is explicitly selectable for development; release qualification remains pending. The plan's `certificate_sha256` and report's `coefficient_certificate_sha256` identify the reused front-end coefficient manifest, not a release certificate for SDM-12. SDM-12 report rows include `coefficient_certificate_scope: "shared-pcmdsd-front-end"`, `qualified` and `sdm12_release_qualification`.

## Contract and implementation

Reference `full.so` SHA-256: `e33660958d4bce623642cbca5c6250265f77aac56606683cfdb00b0a86b8b287`. The frozen coefficient words, planner and arithmetic are imported. The only changes in the frozen sources record actual worker counts. The native adapter uses the speculative entry point, queues up to 32,768 committed samples plus 63 lookahead samples, preserves the 32-sample stride, and drains precisely the committed count. A finite stream is extended by 63 zero-valued lookahead samples; those samples are never written. Explicit continuation is available only to the native test interface. The bit-exact contract begins at admitted native binary64 words, not at PCM resampling. Independent channel streams own their queues and state. In serial channel mode every channel can reuse the creator thread's permitted physical cores; in concurrent channel mode they are partitioned by channel. With three workers, serial mode needs four physical cores in total, and concurrent mode needs four per channel (eight for stereo, 24 for six channels). Unavailable topology/ISA or restricted affinity reduces workers rather than sharing concurrent worker groups. Runtime errors stop the job and are reflected in the report. Deferred pthread cancellation is disabled during speculative calls until workers join and the original affinity is restored; CLI interrupt handling remains cooperative.

On the binary64 line the same profile is available with `--precision 64` on supported native encode and transcode graphs, including AUTO replay. The native coordinator processes channels serially even when `--multi-threaded` is set. Its exact integer normalization (division by a power of two) differs from legacy `sox_sample_t / SOX_SAMPLE_MAX`; identical admitted words, rather than different PCM normalizations, are the R16 parity contract. Existing DSD64/128 mastering defaults retain unity gain and a 0.5 ceiling; the 1.1.2 high-rate front ends and their existing level policy are unchanged.

## Build and checks

Use Autotools, libtool >= 2.4, and the same configure features for both builds. The optional tune is scheduling only, not a baseline ISA requirement. On Linux x86-64 with compiler support the full backend uses isolated ISA objects and runtime CPUID/XCR0 dispatch; `--disable-sdm12-avx512` builds scalar-only. `SOX_DSD_SDM12_BACKEND=scalar` forces the portable reference at runtime. Scalar operation is slow; no real-time promise. The legacy CMake build is not a qualification build for this DSD pipeline. Run `make check-phase08` in a Linux shared-library build (`--enable-shared`); its D9/D10 ELF interposer cannot exercise statically linked libsox. The static build below is intended for performance and the remaining checks.

### Target build: GCC and Clang 21.1.8 + OpenMP

From the source root, use an installed LLVM 21.1.8 toolchain including matching lld and LLVM OpenMP (libomp, `omp.h`, and the unversioned `libomp.so` linker name). Set the paths to the actual installation (distributions may use `lib64` or split resource/runtime directories). Do not silently substitute libgomp for the Clang runtime.

```sh
src=$PWD
LLVM=/opt/llvm-21.1.8
export PATH="$LLVM/bin:$PATH"
OMP_INCLUDE=$(clang -print-resource-dir)/include
OMP_LIB=$LLVM/lib
clang --version
ld.lld --version
test -f "$OMP_INCLUDE/omp.h" && test -e "$OMP_LIB/libomp.so" || exit 1
# Verify both compile and link, before configuring SoX.
printf '#include <omp.h>\nint main(void){return omp_get_max_threads()<1;}\n' > /tmp/sdm12-omp-probe.c
clang -fopenmp -fuse-ld=lld -I"$OMP_INCLUDE" -L"$OMP_LIB" \
  -Wl,-rpath,"$OMP_LIB" /tmp/sdm12-omp-probe.c -o /tmp/sdm12-omp-probe
ldd /tmp/sdm12-omp-probe | grep libomp
/tmp/sdm12-omp-probe
autoreconf -fi
mkdir -p build-gcc build-clang
(cd build-gcc && "$src/configure" CC=gcc --disable-shared --with-sdm12-tune=znver4 && make -j8)
(cd build-clang && "$src/configure" CC="$LLVM/bin/clang" \
  CPPFLAGS="-I$OMP_INCLUDE" LDFLAGS="-fuse-ld=lld -L$OMP_LIB -Wl,-rpath,$OMP_LIB" \
  --disable-shared --with-sdm12-tune=znver4 && make -j8)
# Both configure outputs must report OpenMP -fopenmp and the R16 full backend.
grep -E 'OPENMP_CFLAGS=|HAVE_SDM12_FULL_TRUE=' build-{gcc,clang}/config.log
ldd build-gcc/src/sox | grep libgomp
ldd build-clang/src/sox | grep libomp
make -C build-gcc check-dsd-cli
make -C build-clang check-dsd-cli
```

Configure's `AC_OPENMP` probes compile/link with the chosen compiler and flags. Confirm runtime links above and `sdm_kernel_actual: avx512-r16-full` in each channel's actual encode report; compile-time detection alone does not establish runtime dispatch. The old libtool workaround can disable OpenMP, so use libtool >= 2.4. `--disable-shared` here selects static libsox for paired timing and link wrapping; OpenMP remains dynamically linked. The target Clang 21.1.8 build is an owner qualification gate, not a claimed local result.

### Reference qualification inputs

The independent audit-corrected R16 archive stays outside the source tree because it contains frozen oracle binaries, generator identities, historical evidence and their manifests, rather than production build inputs. The replacement evidence archive preserves the exact original archive at `earlier-return/historical/r16/SoX_DSD64_SDM12_R16_Qualification_Correction_2026-11-30.tar.gz`. Extract it to an independent directory, and point the reference check to the extracted `SDM12_R8` root. A Python environment with NumPy 2.3.5 is mandatory. Install that exact version in a separate environment if needed, and use its `python3` on PATH.

```sh
oracle=/absolute/path/to/SDM12_R8
(cd "$oracle" && sha256sum -c SHA256SUMS_R16_CORRECTION)
printf '%s  %s\n' e33660958d4bce623642cbca5c6250265f77aac56606683cfdb00b0a86b8b287 \
  "$oracle/r16/bin/full.so" | sha256sum -c -
python3 -c 'import numpy; assert numpy.__version__ == "2.3.5"'
make -C build-clang check-dsd-sdm12-reference SDM12_R16_ROOT="$oracle"
```

The target checks the oracle manifest and NumPy version before comparing packed output and complete state and running `test_native.py`, `test_machine.py` and `test_coverage.py` from `correction_2026-11-30/tests/`. For native timing admission, use the explicit independently approved fixture manifest, exact generator environment and corrected `r16/native.py` evaluator per `correction_2026-11-30/HANDOFF.md` §3. Never generate the acceptance manifest by copying timing-receipt hashes. Archived 22-row scope is insufficient for expanded-suite admission.

### Paired target performance and worker lifecycle

Select quiet, permitted, distinct physical cores with `lscpu -e=CPU,CORE,SOCKET,NODE` and `thread_siblings_list`. Example CPU lists below must be checked on the actual host. Avoid other workloads on these cores and record system/frequency state. Python 3.11+ and `readelf` are needed for the benchmark driver. It records the ELF interpreter, DT_NEEDED and RUNPATH/RPATH independently of system `ldd`, which may fail for binaries using another loader.

```sh
python3 tests/dsd/benchmark_sdm12_integration.py \
  --gcc-sox build-gcc/src/sox --clang-sox build-clang/src/sox \
  --cpus 0-7 --seconds 4 --trials 7 --out target-stereo.json
make -C build-gcc/test dsd_test_sdm12_worker_cost
make -C build-clang/test dsd_test_sdm12_worker_cost
python3 tests/dsd/benchmark_sdm12_worker_cost.py \
  --gcc-unit build-gcc/test/dsd_test_sdm12_worker_cost \
  --clang-unit build-clang/test/dsd_test_sdm12_worker_cost \
  --cpus 8-11 --blocks 87 --idle-blocks 1000 --trials 7 --out target-worker-cost.json
```

The stereo driver covers serial/parallel channels, explicit 0–3 workers and the omitted option, and saves wall/CPU time, median/range, actual worker counts and file digests. Each build must reproduce its own output across worker and channel modes. Cross-build file equality is recorded separately because front-end arithmetic is outside the R16 native-word contract. A shortfall or non-full backend invalidates target full-worker comparison but the receipt is retained. The separate diagnostic wraps actual pthread attribute/start/join calls in the production adapter, without modifying the scheduler. Actual join latency includes any outstanding worker computation; the pinned idle-worker control estimates lifecycle cost without planning or scratch allocation. Do not interpret their difference as a pure scheduler overhead or subtract it from throughput. A DSD64 second has 86 full 32,768-sample blocks and a 4,352-sample eligible tail (87 eligible calls). The diagnostic uses 87 full blocks; it is a cost-per-call experiment, not a one-second audio encode. No target measurements are claimed by this correction.

Reproduce sustained replay sampling and the native spectrum using `tests/dsd/test_sdm12_replay.py` and `tests/dsd/measure_sdm12_bands.py` (each has `--help`).

## Release gate

The integration qualification is distinct from approval of the mathematical encoder. Native parity covers both banks, all worker counts, chunking and EOF. Historical B600 full-chain replays cover the unchanged library; integrated replay is a subset. The spectrum is native residual, not an end-to-end PCM frequency response. The original 7970X timing receipts remain unqualified under the corrected evaluator's fixture-manifest/environment rule and do not meet 2x real time. Final performance qualification requires the owner-approved independent fixture manifest, NumPy 2.3.5, the genuine checkout, target hardware and quiet controlled trials. See the accompanying evidence archive for measurements and remaining gates. The redacted source snapshot retains its pre-existing version and source-baseline metadata; it does not establish Git ancestry.

## Native residual spectrum (dB SACD)

Earlier integration engineering build, frozen controller `dfeb6e98b0c3`. Native admitted binary64 input at 2,822,400 samples/s; 0.25 s warmup, 1 s sin^20-tapered total residual, no decimation. All tones have native peak 0.5 (unity SACD); the v3 comparator receives the same native input. These are native modulator residuals, not end-to-end PCM frequency response, DAC noise or an analog dynamic-range claim. Bin bounds in Hz are inclusive. Raw receipt: `earlier-return/qualification/integrated-noise-final.json`.

| Band (Hz) | Silence SDM-12 | Silence v3 | 1 kHz SDM-12 | 1 kHz v3 | 10 kHz SDM-12 | 10 kHz v3 | 21.997 kHz SDM-12 | 21.997 kHz v3 |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| 0-19 | -294.1 | -176.6 | -287.1 | -169.7 | -284.8 | -172.2 | -283.3 | -174.2 |
| 20-19999 | -207.9 | -148.4 | -203.3 | -128.3 | -203.6 | -131.0 | -204.2 | -142.5 |
| 20000-22050 | -212.9 | -150.3 | -208.2 | -144.8 | -209.1 | -144.9 | -208.6 | -116.5 |
| 22051-23999 | -176.9 | -133.2 | -172.5 | -127.6 | -172.3 | -127.6 | -173.2 | -127.6 |
| 24000-29999 | -124.3 | -104.2 | -119.9 | -98.1 | -119.8 | -95.9 | -120.8 | -98.2 |
| 30000-39999 | -65.6 | -76.6 | -61.3 | -70.8 | -61.7 | -70.7 | -62.4 | -70.3 |
| 40000-79999 | -31.0 | -29.1 | -26.6 | -20.3 | -26.8 | -20.3 | -27.3 | -20.1 |
| 80000-159999 | -16.8 | -22.9 | -13.0 | -15.0 | -13.2 | -14.9 | -13.6 | -14.9 |
| 160000-1411200 | 9.0 | 9.0 | 8.4 | 8.4 | 8.4 | 8.4 | 8.4 | 8.4 |

SDM-12 lowers the 20–19,999 Hz residual on these fixtures by 59.5–75.0 dB. Its 30–39,999 Hz residual is 7.9–10.9 dB higher than v3; the trade-off is intentional and remains relevant to downstream ultrasonic filtering. Very low values should not be read as guaranteed hardware noise floors.
