# Phase 08 owner amendment 14 — DRAFT, not approved

Base: e97f5143df583ea1520e94ca9b38f8b070b6b4c0 (SoX DSD 2.0.1).

The ledger records changes to pinned paths only. No guard or sealed reference edits are committed.

Ledger: `docs/dsd/amendments/ledger-2.0.2.tsv`

Ledger SHA-256: `ea013ef8eb5e116b2a4050c3ac92c73709b6fe5ce16c4dcb91fa6f96bf9207f0`

| Path | Final SHA-256 |
|---|---|
| `src/Makefile.am` | `ecfe3048e5be3e8dc90bb61c39474b5cf583e38d37f39fc71965769288d0aa2b` |
| `src/dsd_decode.c` | `fcf334f79c3f638425676f6a8067652b676ab90c1fcdbf819582e48099c40ac8` |
| `src/dsd_f64.c` | `bb0615a39143f9aaac3797988902cfcd24ce988f9123a7c1e049fa99b47b1506` |
| `src/dsd_f64.h` | `36d6b5d8384dbbb39022fb454ff1db146d47d6ff9e298116832edd4976196900` |
| `src/dsd_sdm12.c` | `302f0c09f899c8ade84810b50ceba379dcd47cdbdae24acfe6c0681a7336fb76` |
| `src/dsd_sdm12.h` | `2b88b83fd2612b5ef23d6e72917f57779991dee4ff4289a28d86490c5e927c4d` |
| `src/dsd_sdm7.c` | `0ff37f7ab6c60b6887e440d718f4c1fae42695bd0e36aaeb9a06fdb0e1fb891f` |
| `src/dsd_sdm7.h` | `aae99d9e578daee093c95931c4758766d574d9052370a8bbd34855379034e7aa` |
| `src/dsd_stats.c` | `d2f64f91ca16b151c3559214642b297c89ccf4f30d6a51bbd644fba76db6af67` |
| `src/fft4g.c` | `206f04f23723d790a06c71002b514e7b2496e1f0ff99ac0ec2291354b100c047` |
| `src/pcmdsd.c` | `29566c4b1b7e320a7d0ca79825aa8ac05d260a8ca4068945781c1bf40b853773` |
| `src/pcmdsd.h` | `5c9d26101de3e56f3882292fe300f87f16c05ebb63111dc6d29d637c3d437e56` |
| `src/rate.c` | `199e6b57fe15ce7a81a4411ee6612f68dba32a06e73c19d80f4bce9c53f2fb57` |
| `src/rate_internal.h` | `ef284d1130cbc9ed27d49dc71720e558a724c057f5d41a76647db5ef256ac557` |
| `src/sox_ng.c` | `1cb7e5c99ca7d29708ae364c393f395a5b937198d2a0cea43bbb3d67f1a97323` |

Where the pins are:

- `immutable_reference_guard.py`: `src/Makefile.am`, `src/dsd_f64.c`, `src/dsd_f64.h`, `src/dsd_sdm12.c`,
  `src/dsd_sdm12.h`, `src/dsd_stats.c`, `src/pcmdsd.c`, `src/pcmdsd.h`, `src/sox_ng.c` (AM3 source table);
  `src/dsd_sdm7.c`, `src/dsd_sdm7.h` (AM6 table); `src/dsd_decode.c` (AM1 source table).
- `reference_cascade.py`: `src/rate.c`, `src/rate_internal.h` (certified encoder front end) and
  `src/fft4g.c` (exact W2 FFT source).

Why each file changed: 2.0.2 replaces the experimental W7 front end with worker teams (OI-PERF-03;
`dsd_f64`, `pcmdsd`, `dsd_sdm7`, `dsd_sdm12`, `dsd_stats`, `rate`, `sox_ng`) and removes per-sample work
from decode and encode (OI-PERF-01/02; `dsd_decode`, `pcmdsd`, `sox_ng`, and `fft4g.c`, where the bit
reversal swaps each complex word as one unit). `sox_ng.c` also has the staged output (OI-W10-16).
Output is byte-identical to the base.

Owner approval required before updating any qualification pin.
