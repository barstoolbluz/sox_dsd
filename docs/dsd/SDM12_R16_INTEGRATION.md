# SDM-12 R16 integration

Development profile `encode.sdm12.v1.dsd64`, alias `sdm12`. Existing default and low-level effects are unchanged. Controller `dfeb6e98b0c3` is selected for its lower ultrasonic residual of the two frozen banks. The controller, unity SACD gain and zero default speculative workers are proposed owner decisions; the profile remains explicit pending owner acceptance.

## Contract and implementation

Reference `full.so` SHA-256: `e33660958d4bce623642cbca5c6250265f77aac56606683cfdb00b0a86b8b287`. The frozen coefficient words, planner and arithmetic are imported. The only changes in the frozen sources record actual worker counts. The native adapter uses the speculative entry point, queues up to 32,768 committed samples plus 63 lookahead samples, preserves the 32-sample stride, and drains precisely the committed count. A finite stream is extended by 63 zero-valued lookahead samples; those samples are never written. Explicit continuation is available only to the native test interface. The bit-exact contract begins at admitted native binary64 words, not at PCM resampling. Independent channel streams own their queues and state. Permitted physical cores are partitioned by channel; unavailable topology/ISA or restricted affinity reduces workers rather than sharing worker groups. Runtime errors stop the job and are reflected in the report. Deferred pthread cancellation is disabled during speculative calls until workers join and the original affinity is restored; CLI interrupt handling remains cooperative.

## Build and checks

```sh
autoreconf -fi
mkdir build-sdm12 && cd build-sdm12
../configure CC=clang --with-sdm12-tune=znver4
make -j4
make check-dsd-sdm12
make check-dsd-sdm12-reference SDM12_R16_ROOT=/absolute/path/SDM12_R8
```

The optional tune is scheduling only, not a baseline ISA requirement. On Linux x86-64 with compiler support the full backend uses isolated ISA objects and runtime CPUID/XCR0 dispatch; `--disable-sdm12-avx512` builds scalar-only. `SOX_DSD_SDM12_BACKEND=scalar` forces the portable reference at runtime. Scalar operation is slow; no real-time promise. Clang plus Zen 4 scheduling is recommended for target timing, GCC is supported for correctness. Channel concurrency requires OpenMP support. The existing legacy CMake build is not a qualification build for this DSD pipeline; use Autotools.

The separate audit-corrected R16 archive is needed only for full reference qualification, with NumPy 2.3.5. It retains the audit corrections, frozen reference library and historical replay/measurement evidence. The quick check uses the production CLI and native lifecycle tests; the reference check compares all packed output and complete state and invokes the corrected audit regression scripts. Reproduce sustained replay sampling, full spectrum and stereo/CPU benchmark with the respective `tests/dsd` scripts (each has `--help`).

## Release gate

The integration qualification is distinct from approval of the mathematical encoder. Native parity covers both banks, all worker counts, chunking and EOF. Historical B600 full-chain replays cover the unchanged library; integrated replay is a subset. The spectrum is native residual, not an end-to-end PCM frequency response. The original 7970X timing receipts remain unqualified under the corrected evaluator's fixture-manifest/environment rule and do not meet 2x real time. Final performance qualification requires the owner-approved independent fixture manifest, NumPy 2.3.5, the genuine checkout, target hardware and quiet controlled trials. See the accompanying evidence archive for measurements and remaining gates. The redacted source snapshot retains its pre-existing version and source-baseline metadata; it does not establish Git ancestry.
