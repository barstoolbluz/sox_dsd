# DSD256 R5 default (Amendment 7)

The owner selects `encode.mastering.v4.dsd256` (R5 stationary direct controller
`fe64aaaaeab60a3305f3beae325d8a5edf5fa44c929569d2811775e50e4ffd8f`) as the DSD256
default on both legacy PCM and binary64 PCM routes. This is owner qualification,
not a new all-input stability theorem. The 352.8 kHz/117-tap 1.1.2 FIR is unchanged.
The exact v1 selector remains replayable with legacy precision, 0.9 default gain,
0.45 warn ceiling, guard/recovery and its existing stability warning.

R5 uses unity SACD gain, warn clipping at +/-0.5 and strict admission at exactly
+/-0.5. Fixed headroom overrides default gain; auto headroom measures the
interpolated peak and targets 0.5. The DSD512 and legacy-precision DSD1024
level policy remains unchanged. When R5 was integrated, this note also said that
DSD512/1024 could not use the binary64 composite encoder and that binary64
decoding was limited to DSD64/128. Current state: binary64 DSD1024 encoding uses
SDM1024 only; the binary64 gate change of 2026-12-24 added binary64 encoding at
DSD512 (v2 only) and binary64 decoding at DSD256, DSD512 and DSD1024. `sdm8`
still selects the v3 DSD64/128 profiles.

The original `fixed-gain.c` and leader JSON are retained without edits in
`src/sdm256/`. Two namespaced objects compile with strict binary64 semantics.
Only the AVX2 object adds AVX2 and POPCNT. The dispatcher tests both capabilities;
`SOX_DSD_SDM256_BACKEND=auto|portable|avx2` selects a diagnostic tier at context
creation. An unsupported or invalid forced tier fails initialization. Reports
identify the actual tier and full candidate ID.

Each admitted native sample commits directly; the pump requires no extra EOS
horizon, padding, lookahead or recovery. The composite failure path discards the
failed pump call's output, latches the error and reports channel, native frame
and reason. The existing CLI cleanup removes failed regular-file output; already
written pipe bytes cannot be recalled. Logical native count excludes DSF container
padding. `--multi-threaded` uses the existing flow scheduling; no worker option
is added. The two PCM routes can produce different native input words because
legacy integer-carrier normalization differs from exact binary64 normalization.
The kernel's identity contract applies to the same native-rate binary64 samples.

Run `make check-dsd-sdm256` for focused native and CLI regressions. The commission
evidence runner separately compares packed bits and all 19 committed state words,
sample count and history against independent R5 receipts and library calls.
