# Phase 08 owner amendment 15 — DRAFT, not approved

Base: 419aadcf5fdf7a57a4f04e6079208e8686bf6dd3 (SoX DSD 2.0.2).

The ledger records changes to pinned paths only. No guard or sealed reference edits are committed.

Ledger: `docs/dsd/amendments/ledger-2.0.3.tsv`

Ledger SHA-256: `3a21e9b187410d8d3bdb4acff18a5b1822d06512393cd2e40dc04be7bdb4f469`

| Path | Final SHA-256 |
|---|---|
| `src/Makefile.am` | `2ada9d12c3687ad5f6711de01a88859a032aa215bcc06f7faab0a37b39485dc0` |
| `src/dsd_decode.c` | `5bcd44ee596d56a38e2e66d3cc8caef09526d386973ee236912418bb8cd5b5f3` |
| `src/dsd_f64.c` | `f46eaf088d1b885261c2b118cffa886047431c3ff4d1292e601c7f9048186e3a` |
| `src/dsd_f64.h` | `036760cdf842d569d42e86aa1cd47e8e8ce0c0ab517ff8697887f5fd5cb2a652` |
| `src/dsd_sdm256.c` | `c619bdce326703edf05f032d64a7ed24449984ed03ac7943729967f7e9613745` |
| `src/dsd_sdm256.h` | `a3ba73d8a79a31388120f10658e32d4e9cc4eeea98b70beebba20924f18bb268` |
| `src/dsd_sdm512.c` | `b59f3202f39d0a9bdada4f0004c56568019751b7f4469af091f579ec0154398f` |
| `src/dsd_sdm512.h` | `e66fb9a54a89a5a740614c78f58332e014816de3ea8c192a4294014e4a42acaf` |
| `src/effects_i_dsp.c` | `7f2b62efd1b2dfbf049886e5733aac504058d44f0201d0486f39af9904ae1bd2` |
| `src/pcmdsd.c` | `fd88bd492cacdff3a747e2986909f7cd413cd3a8705f20eec62aee2d3677e981` |
| `src/pcmdsd.h` | `768d40f4a94913c969afd8ee4ece172f01de80a3e638786c228de40441f92a7b` |
| `src/rate.c` | `804e9eeb3aef4f1d50c3cb7cc92750714f9a6e371f4be652522253318114a557` |
| `src/rate_internal.h` | `14b976d15590869de7be24e036ac917382fe41d1ed12d89e7d1d1aa2e160c2d4` |
| `src/sox_ng.c` | `6739e34b79fb61eda4a8d6e04e5a9bd318eaba11c06d6a9b34082e0f2813d97e` |

Where the pins are:

- `immutable_reference_guard.py`: every path above except `src/rate.c` and `src/rate_internal.h`.
- `reference_cascade.py`: `src/rate.c`, `src/rate_internal.h`, `src/pcmdsd.c` and `src/pcmdsd.h`.

Why each file changed: 2.0.3 speeds up binary64 encode and decode (OI-PERF-06). The modulator
files (`dsd_sdm256`, `dsd_sdm512`) gain an entry point that runs a block on a look-ahead kernel and
keep the reference kernel for the rest; `pcmdsd` and `dsd_f64` work in batches; `rate.c` and
`effects_i_dsp.c` run independent interpolator blocks side by side; `dsd_decode.c` runs its filters
over long spans; `sox_ng.c` uses the whole worker team and scans blocks for excursions. Output is
byte-identical to the base.

Owner approval required before updating any qualification pin.
