# SDM-7 R13-FP-01 integration (2026-12-02)

`--encode sdm7` (exact ID `encode.sdm7.v1.dsd64`) explicitly selects controller
`dfb69521a1daeef3cb05c99c8816b8ed7b2a113679be8cf1c3a5c763069fb09e` at DSD64.
Both precision routes use the shared DSD64 front end, unity SACD gain and a
±0.5 warn-and-clip ceiling. The per-rate default does not change. The profile
is development-selectable, not release-qualified. Any kernel failure aborts
without recovery, resetting state or retaining a failed output block.

## Runtime and workers

The baseline dispatcher tests AVX-512F/DQ/VL/VPOPCNTDQ, BMI2 and POPCNT;
otherwise it tests AVX2 and falls back to the portable independent-path
planner. The R8 AVX2 specialization checks its additional FMA/BMI2/POPCNT
requirements internally; on other AVX2 hosts the exact independent-path
planner is used from the isolated AVX2 translation unit. All five translation
units use strict binary64, no contraction and no fast-math. FP admission
rejects non-nearest rounding (including MXCSR-only changes), FTZ and DAZ.
`SOX_DSD_SDM7_BACKEND=portable|avx2|avx512|auto` is a test override; unsupported
forced tiers fail, never execute illegal instructions. Report rows name the tier.

`--sdm7-workers 0..3` (default 3) counts extra workers per channel. AVX-512
uses the serial R13, weighted d80/w80, stagger2 d80/w80 and stagger2 d76/w96
configurations, respectively. Linux workers use distinct permitted physical
cores; serial binary64 channels reuse a core group, concurrent channels use
disjoint groups. Reduced availability reduces the count; the report records
minimum/maximum actual counts over calls committing at least 128 samples.
On AVX2 and portable all requests provisionally run serially, with a shortfall
warning and actual zero workers. This is an open owner decision, not a release
claim. Non-Linux builds likewise run without the Linux worker pools.

## Stream contract

The adapter owns a bounded input queue (32768 committed samples plus 64
lookahead) and bounded output queue. A full queue commits 32768 native samples;
only the committed prefix is removed. At EOF all complete 64-sample blocks use
the R13 ABI with `final=1` and the actual remaining available samples, including
any final partial block as lookahead. A remaining 1–63 samples use the same
portable exact independent-path search, with horizon equal to the real
remainder and the same pinned controller, ranking, constraints and recurrence.
No zeros, repeated input, synthetic samples or speculative states are committed.
The final partial block is an explicit adapter policy outside R6's ABI, not a
claim of R6 parity for an unrepresentable call. EOF is idempotent; successful
output length and statistics count exactly the real native input samples.

## Source provenance and qualification

`src/sdm7/common` contains the unchanged selected R13 corrected driver
(`experiments/r10/adaptive-driver.c`), shared headers/includes and R6 scalar
source (`src/sdm7.c`) from the innermost corrected `sdm7-r7` tree. The three
R13 overlap includes are the unchanged `experiments/r13/rank-anchor-positive-*`
files. `src/sdm7/avx2/overlap_simd.inc` is the unchanged R8 `experiments/r8/avx2.inc`.
The five outer `.c` files only namespace the ABI and select the imported
implementation, except the portable wrapper also implements the true-short
final commit. `dsd_sdm7.c/.h` implement the bounded stream and dispatch.

Run `make check-dsd-sdm7`. For differential evidence, set `SDM7_R13_ROOT` to
the innermost extracted corrected tree and run `make check-dsd-sdm7-reference`.
The reference script uses the frozen portable R6 binary, compares each bit,
seven binary64 states and telemetry, and cross-checks the four supplied full
spectral witness receipts. It writes versioned atomic receipts per attempt. Version 2 binds the checker,
frozen oracle, controller, native unit, exact stimulus and recomputed full
expected result; execution diagnostics must identify the requested tier, sample
count and actual worker interval. Only full-coverage successes are reusable.
AVX-512 shortfalls are retained as scoped numerical evidence (exit 2, not
qualification), and are rerun on resume. The authorized serial portable/AVX2
policy remains full coverage for those tiers. Completed failures block a pass
regardless of input receipt ordering; investigate, retain the failed campaign,
and start a separately identified fresh campaign after resolving the cause.
Interrupted or absent cases are rerun. Version 1 receipts are historical only
and cannot be resumed: they do not bind the exact stimulus or checker semantics.
Use distinct output files for each resumed campaign; the result records the
selected scope, all selected attempts, and verified coverage by unique case.
The supplied R3 1800-second DC soak is not a new R13 soak; no music corpus has
qualified SDM-7. The release marker stays pending owner and target-host acceptance.
