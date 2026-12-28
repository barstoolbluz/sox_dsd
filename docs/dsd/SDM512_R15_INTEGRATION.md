# R15 DSD512 integration

The owner commission of 2026-12-03 selects `encode.mastering.v3.dsd512`,
SDM-8 controller `1179bb1a7061a6d95d37e3551d6c11be0038067f95a5cbb86b89468d9e4b61c1`,
for both PCM routes. It uses the unchanged 81-tap 1.1.2 FIR at 352800 Hz
(88200/148200 Hz edges). PCM full scale maps to native 0.5; default gain
is 1, warning/auto-headroom ceiling is 0.5, and strict admission is
exactly +/-0.5. The historical v2 exact ID retains 0.9 gain, 0.45
warning ceiling, guards, recovery and warning; binary64 PCM rejects it.
The DSD1024 policy and all other encoder selections remain unchanged.

## Frozen reference and native controller

The candidate `.beam` and `.json` are copied verbatim. Run
`python3 src/sdm512/generate-config.py` (see its usage) to verify the
hexadecimal binary64 configuration. `reference/` contains the R11
source and R15 selector, with three changes: the beam include selects
`r15_select.h`, the native CLI main is static, and the selector returns
an invariant failure rather than calling `die` on an empty top-four
selection. The native executable's command-line and filesystem paths
are not entry points in SoX. The AVX-512 wrapper uses its exact planner
and ordered vector commit; lower tiers implement the same recurrence,
path ranking, population checks and tie ordering. The dispatch/streaming
translation unit handles the common admission, status and EOF rules.

## Runtime tiers

`SOX_DSD_SDM512_BACKEND=auto|avx512|avx2|avx|portable` controls the kernel;
unsupported or unknown forced values fail at creation. Automatic selection
checks AVX-512F/DQ/VL/VPOPCNTDQ, AVX2, AVX and POPCNT; AVX2 requires AVX
and AVX2, and AVX requires AVX. CPUID OSXSAVE and XGETBV verify the required
OS state (XMM/YMM, plus opmask and ZMM for AVX-512). The baseline objects
use the configured baseline ISA. AVX2 and AVX disable POPCNT and FMA; the
AVX-512 flags specify no FMA before enabling AVX-512 (Clang's feature
model otherwise disables AVX-512). All objects disable contraction,
fast math and reassociation; the object audit must confirm absence of
FMA instructions. The floating-point environment must use round-to-nearest
without FTZ/DAZ. No new worker option is introduced.

## Stream and failure contract

A block contains exactly 96 native inputs, plans 96 decisions with four
retained paths, then commits atomically. Input and output staging are
bounded by 96 samples each. Complete-block output and state depend only
on the committed prefix. At EOF, if 1 to 95 inputs remain, plan a full
96-sample block using positive-zero extension and commit only the real
prefix; the state and native sample count never include the extension.
An empty tail does not invoke the planner. Native buffering adds at most
95 samples of lookahead (about 4.21 microseconds at DSD512), in addition
to existing frontend buffering. Container padding is unchanged and is
not part of the logical native sample count.

Admission, search exhaustion, FP environment or internal invariant failure
is terminal; a failed block publishes neither decisions nor state. There
is no reset, recovery, gain reduction or alternate controller. SoX follows
the existing composite transaction: the failed processing batch publishes
no output, a failed regular output file is removed, and a pipe can already
contain earlier completed batches. Reports identify the failed channel,
block start and controller status/depth. Warning clipping is the existing
explicit selected-profile input policy, not controller recovery.

## Owner-approved spectral exceptions

The owner qualified the new profile on the supplied R15 native evidence,
not a new library corpus or proof of indefinite stability. Four SPEC_rev2
misses (dB SACD) were accepted: near_dc, 20 Hz-20 kHz, -293.776 vs -294;
plus and minus, 35-40 kHz, -249.978 vs -250 each; edge, 20-24 kHz,
-288.784 vs -290. The other seven fixtures met every band. These are the
native reference measurements, not new SoX frontend measurements. The
integration evidence separately records completed tests and open gates.
