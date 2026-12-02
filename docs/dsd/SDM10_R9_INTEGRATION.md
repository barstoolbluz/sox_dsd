# SDM-10 R9 DSD64 integration (2026-12-01)

The explicit `sdm10` and `encode.sdm10.v1.dsd64` selectors bind only to
DSD64. Defaults and SDM-12 admission stay unchanged. The shared DSD64
mastering SRC/FIR, normalization, headroom and clip policy serve both
precision routes. PCM full scale maps to 0.5 native; warn mode clips only
interpolated excursions beyond ±0.5. Strict mode refuses overloads.

The immutable R4 PERF3 production kernel and headers in `src/sdm10/`
select table 3, candidate
`1b9154348dda83760c843df7a904b64f4b2f2c2a34e27343d88574f879da9641`.
The R4 `opt_auto` build dispatches to AVX2 where supported and portable
otherwise. No FMA contraction, fast math, LTO, PGO or forced AVX-512 variant
is used. Test-only R4 observer, telemetry and DC tools are not linked or
shipped as production sources. A channel owns one kernel state; the
constant-input eight-sample predictive objective does not consume future
samples. Native blocks therefore need no padded lookahead.

`--plan` and `--report` show `qualified: true` and the candidate identity.
The coefficient certificate applies to the shared front end, not a new
modulator proof. The report gives the actual dispatch, the numeric kernel
status and cumulative `sdm10_guard_interventions` per channel. Guard
interventions are not fatal: the kernel's guarded decisions are emitted,
and a warning at teardown identifies each affected channel once.

## Owner qualification and limitations

The owner's Threadripper qualification on December 1 passed 22/22 native
fixtures and sealed witnesses, API/FP environment tests, SoX supplement,
and DC replay. The owner's 240-entry music corpus (85.8 hours) had no guard
or population violations. The owner waives the 1800-second signed-DC soak
and accepts the ultrasonic noise above 40 kHz (worst +5.2 dB versus SDM-8
in 160–320 kHz).

**Sustained near-full-scale DC may be unstable.** The −0.4995 native DC
case failed in second 419 of a 600-second soak: 821,729 guard interventions,
367,662 population violations, and state s0 excursions −7.50…+6.50 in that
second. The other three signed-DC cases remained clean to 403–430 seconds
when stopped. This is an accepted limitation, not a mathematical stability
claim or a correction to the R9 modulator. Avoid sustained near-full-scale DC.
