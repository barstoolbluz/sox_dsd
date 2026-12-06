# SDM-7 R13-FP-01 integration (2026-12-02)

`--encode sdm7` (exact ID `encode.sdm7.v1.dsd64`) explicitly selects controller
`dfb69521a1daeef3cb05c99c8816b8ed7b2a113679be8cf1c3a5c763069fb09e` at DSD64.
Both precision routes use the shared DSD64 front end, unity SACD gain and a
±0.5 warn-and-clip ceiling. The per-rate default does not change. The profile
is development-selectable, not release-qualified. Any kernel failure aborts
without recovery, resetting state or retaining a failed output block.

## Runtime and workers

The baseline dispatcher chooses AVX-512, AVX2, AVX, then portable. It checks
AVX OS state support through the compiler CPU builtins, the SSE3/SSSE3/SSE4.1/
SSE4.2/POPCNT floor, AVX2/FMA/BMI2 for the two higher tiers, and AVX-512F/DQ/VL/
VPOPCNTDQ for the highest tier. `SOX_DSD_SDM7_BACKEND=portable|avx|avx2|avx512|auto`
forces a supported tier for testing; an unsupported request fails. The report
names the actual tier. CPUs with AVX2 but without the additional requirements
use AVX automatically. The AVX object uses `-mavx -mssse3 -mpopcnt` on the x86-64
baseline, never FMA, AVX2 or BMI. It uses a four-lane non-fused Lyapunov
rank screen with a separately verified binary64 absolute rank-error bound.
Uncertain ordering uses the original triangular potential and unsigned code
tie order. Out-of-domain and non-pinned controllers use the original exact
independent-path planner. All objects retain strict binary64, no contraction
and no fast-math. FP admission rejects non-nearest rounding (including MXCSR-only
changes), FTZ and DAZ.

`--sdm7-workers 0..3` (default 3) counts extra workers per channel. AVX-512
retains the serial R13, weighted d80/w80, stagger2 d80/w80 and stagger2 d76/w96
configurations, respectively. AVX2, AVX and portable run serially. The AVX2 speculative implementation
is retained for research, but allocation is disabled under the owner's
serial-AVX2 decision. Requested and effective counts remain distinct.

Linux workers use distinct permitted physical cores; serial binary64 channels
reuse a core group, concurrent channels use disjoint groups. Reduced
availability reduces the count; the report records minimum/maximum actual
counts over calls committing at least 128 samples. Non-Linux builds run
without Linux worker pools. Actual counts describe the allocated worker pool,
not the number of useful speculative hits.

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
The five original outer `.c` files only namespace the ABI and select the imported
implementation, except the portable wrapper also implements the true-short
final commit. `dsd_sdm7.c/.h` implement the bounded stream and dispatch. The original R8
AVX2 file remains in the distribution as a frozen comparator. The initial
`avx2_fast` planner used the certified fused rank screen, fixed slots, a
rolling 27-bit population window and separate cost and potential arrays.
The AVX1 follow-ups developed a four-lane combined-score planner in
`avx/overlap_simd.inc`. Its certified combined cumulative
score eliminates the separate candidate cost and potential arrays. When the
rank gap is uncertain, exact reference arithmetic replays the path from the
immutable root (at most 128 steps per candidate). The midpoint-first cutoff
and packed history/population reduce the hot working set. Fixed survivor
slots retain deferred exact advancement. Each 32-bit word holds a 27-bit
history and five-bit population; XMM integer arithmetic updates both; AVX bitwise operations update the
64-bit path codes without FP arithmetic. Each population is the popcount
of the low 27 history bits: subtract the outgoing bit and add the incoming
bit, copying the packed word on duplication. Plain BSF and shifts replace BMI
operations. No fused arithmetic enters the approximate screen.
The third AVX-only follow-up defers DC advancement with the selected state,
repeating the exact two rounded operations `d + (y - input)` after copying
parent slots. Thus the child DC array and its blends are unnecessary. After
the first decision, each live parent has admitted DC, so a positive child
need only check the upper cap and a negative child the lower cap; the root
still checks both. If all plan inputs have magnitude at most
`0x1.ffffcp-2` (0.4999990463256836), every wholly internal 28-decision window
at layer 28 or later begins and ends within the DC cap. The sum of its
28 signed decisions has absolute value at most
`8 + 28*INPUT_MAX + 28*2^-49 < 22`. Because this sum is even, the population
is 4..24. The exact-rational certificate verifies the rounding allowance;
no population test or history update is required after layer 27 on this
gated domain. The original test remains for early windows and for any plan
containing an input outside the domain. The root is not assumed admitted.
The debug build independently reconstructs every live prefix and compares
all child DC/population admission masks to the scalar reference. A common
layer function specializes the full-beam path without changing arithmetic.
The fourth AVX-only follow-up separates deferred exact advancement and child
rank generation into two passes. The double-precision rank, score, state,
DC, and history arithmetic are unchanged. In the overlapping-sibling case,
eight-lane AVX binary32 keys partition the rank interval, not the controller
state or exact cost. The pivot P brackets the required count in rounded key
space. A key equal to P represents values within |P|*2^-24 + 2^-150; the
screen uses pad = R5_EPS + (|P|+1)*2^-24. Strict lower and inclusive upper
comparisons conservatively enclose the candidate interval. Exact replay
resolves candidates inside that interval, with the original path-key tie
order. A failed cardinality check returns to binary64 partitioning. The
certificate verifies the bucket separation and finite pivot bound. In an
MXCSR environment with unmasked exceptions the AVX planner uses the existing
exact independent-lane path instead of introducing narrowing traps. As with
other arithmetic, sticky exception status is not a parity observable; the
rounding and denormal-control contract is unchanged.

The sixth AVX-only optimization branches directly from the fourth; the
fifth-round batched exact replay remains an alternative, not part of this
candidate. The sixth defers preferred-child mask construction until a
certified separated sibling cutoff. With one or more legal children in
every parent slot, the 24 legal sibling minima precede all other ranks
when the gap exceeds the certified margin. The mask is recovered from the
original binary64 ranks with the compact sign-validity masks, ignoring
invalid ranks. Overlapping cuts use the unchanged interval classifier.
In the full population-free steady path, both signs use the existing
binary64 child arithmetic together, with a fast path for groups in which
both signs are admitted. The slow path and exact admission checks remain
for early and population-required layers. Debug checks cover both sign
masks independently. No reference, worker or other-backend change.

The seventh AVX-only optimization shares the approximate quadratic between
negative and positive siblings. Its exact-real polynomial identity and the
new non-fused rounding bound are verified by the same certificate. Exact
state and DC advancement, legal-sign admission and reference replay retain
their existing operation order. For the first 28 layers, population is the
retained root-history count plus the count of positive prefix decisions.
Given a DC-admitted root and the input prefix, the nearest forbidden count
on either side can be excluded by the DC cap with a conservative rounding
margin. If all early windows and the existing internal-window input gate
pass, a separate planner specialization omits rolling history throughout.
Otherwise the original population checks remain until the certified wholly
internal window begins. Debug builds independently reconstruct the history
and check every child mask, including those admitted by the shortcut.
No worker or other-backend change; physical Sandy Bridge qualification
remains open.

The AVX2 follow-up instantiates the same certified planner via
`avx2_fast/overlap_simd.inc`, with the original AVX2/FMA/BMI2/POPCNT ISA
floor and cancellable speculative prefix hook. Explicit fused multiply-add
and fused negative multiply-add are used only in approximate rank arithmetic.
The combined score, early and internal population proofs, eight-lane
partition, separated-sibling shortcut and exact replay are shared. Worker
proposals remain advisory; the committed prefix and root identity checks
are unchanged. The worker entry also respects the SIMD trap-mask gate.
The AVX1 instantiation has no worker hooks and retains its non-fused
arithmetic; the native AVX1 object was byte-identical in both local builds.
The imported files, portable/AVX-512 tiers, frontend and worker policy do
not change. Narrowing and approximate arithmetic can alter sticky SIMD
exception flags; the numerical parity contract covers output, committed
state and telemetry, not those sticky flags.

The exact-rational certificate (`tests/dsd/verify_sdm7_avx_lyap.py`) proves
that the non-fused AVX and explicitly fused AVX2 recurrences fit the existing
selection margin for all 128 layers; uncertain ranks are recomputed using
the reference operation order. Reproduce with `make check-dsd-sdm7-reference
SDM7_R13_ROOT=/path/to/sdm7-r7` (both certificates run first).

Run `make check-dsd-sdm7`. For differential evidence, set `SDM7_R13_ROOT` to
the innermost extracted corrected tree and run `make check-dsd-sdm7-reference`.
The reference script uses the frozen portable R6 binary, compares each bit,
seven binary64 states and telemetry, and cross-checks the four supplied full
spectral witness receipts. It writes versioned atomic receipts per attempt. Version 2 binds the checker,
frozen oracle, controller, native unit, exact stimulus and recomputed full
expected result; execution diagnostics must identify the requested tier, sample
count and actual worker interval. Only full-coverage successes are reusable.
AVX-512 shortfalls are retained as scoped numerical evidence (exit 2, not
qualification), and are rerun on resume. The authorized serial portable/AVX/AVX2
policy remains full coverage for those tiers. Completed failures block a pass
regardless of input receipt ordering; investigate, retain the failed campaign,
and start a separately identified fresh campaign after resolving the cause.
Interrupted or absent cases are rerun. Version 1 receipts are historical only
and cannot be resumed: they do not bind the exact stimulus or checker semantics.
Use distinct output files for each resumed campaign; the result records the
selected scope, all selected attempts, and verified coverage by unique case.
The independent partial-tail checker also covers all four tiers and all requested worker counts, reporting actual worker coverage where complete 128-sample calls occur.
The supplied R3 1800-second DC soak is not a new R13 soak; no music corpus has
qualified SDM-7. The release marker stays pending owner and target-host acceptance.
