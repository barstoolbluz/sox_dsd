# Phase 08 owner amendment 16 — DRAFT, not approved

On top of the Amendment 15 draft (`docs/dsd/amendments/PHASE08_OWNER_AMENDMENT_15_DRAFT.md`, unchanged).

Base: 618d81edae742aa2439671ff081293f29922e23a (SoX DSD 2.0.3 development).

The ledger records changes to pinned paths only. No guard or sealed reference edits are committed.

Ledger: `docs/dsd/amendments/ledger-2.0.4.tsv`

Ledger SHA-256: `e30e93369dcb9fef194e319dcd3021133ffe1d8257663755639c732ca6d0f639`

These hashes replace those of the Amendment 15 draft for the same path; its other paths are unchanged.

| Path | Final SHA-256 |
|---|---|
| `src/Makefile.am` | `6dfd2ef9839722bb17ef1311ecf34e34a7a9111f7a1d14fa5ca1c436f62017e3` |
| `src/dsd.h` | `649047e78aabf03e44488e0f62323175e7db7d4524a1f8b711396873a00de92c` |
| `src/dsd_f64.c` | `b9cbeebae1eeded7fd56c2da0ddac0219396e52264fb4521e5e2349d7cc27c34` |
| `src/dsd_f64.h` | `0c81f5b5a9dbb09b0a263c0a2c3e46c65aebcb28cc2a66412159fe1e8afc4036` |
| `src/dsd_plan.c` | `3d6b4f0af534e0992edd3ef4b23a640b9d30dda3114222baea8d7114ba85277a` |
| `src/dsd_sdm7.c` | `d2e423338a463981d70f1f6a25319fab02557109560cf9456df9f47dff49581d` |
| `src/dsd_sdm7.h` | `b89524131e4c451e6072bc7dffa226b8bc69b0d2965b2cac6d91580791e4deb2` |
| `src/effects.c` | `8174b7ed076d037f2bb6fc9b527b4e5352c44f0ad4e917cb5bad13147c753482` |
| `src/pcmdsd.c` | `f712e425e8ddeb806ddb61d8107082abff0071f8554f7d5614c21cc8123b9897` |
| `src/pcmdsd.h` | `74db5a49b81e621b40bd1b7b4523cc5b28de0e432327b80a0545fe0cb57dc734` |
| `src/rate.c` | `7b8110d74e6a58495e89dbebf4a3132925c40f45fcef4df0a731255472ecb423` |
| `src/rate_internal.h` | `149caddcdc6b1c7351f445bc57077b59e12d03d2df66c4e9bccf76fd9d204579` |
| `src/sox_ng.c` | `2c34f2da884266a21573c7bfbedd5f773eb88e4d5078a4221c8d3116c66f64ae` |

Where the pins are:

- `immutable_reference_guard.py`: every path above except `src/rate.c` and `src/rate_internal.h`.
- `reference_cascade.py`: `src/rate.c`, `src/rate_internal.h`, `src/pcmdsd.c` and `src/pcmdsd.h`.
- `unified_reference.py`: none.

Why each file changed:

- `src/Makefile.am`: new sources, and one export that a shared library needs (OI-PREC-01, OI-TST-14).
- `src/dsd.h`, `src/sox_ng.c`: binary64 outputs, effects, dither and DoP (OI-PREC-01), staged output (OI-W10-17),
  one failure rule (OI-W7-03), standard-precision decode on the worker team (OI-PERF-05).
- `src/dsd_plan.c`: the plan admits the binary64 outputs and effects (OI-PREC-01).
- `src/effects.c`: the binary64 chain takes its effects where SoX adds them (OI-PREC-01).
- `src/dsd_f64.c`, `src/dsd_f64.h`, `src/pcmdsd.c`, `src/pcmdsd.h`: where a refused frame stops the encoder (OI-W7-03).
- `src/dsd_sdm7.c`, `src/dsd_sdm7.h`: cores for the workers of each channel of a team (OI-W7-03).
- `src/rate.c`, `src/rate_internal.h`: the `rate` effect also takes and gives binary64 samples, for the binary64
  effects chain (OI-PREC-01), and the decoder asks how much the resampler still holds (OI-W10-18). The filters
  and the 32-bit path are unchanged.

Output that 618d81ed gives is byte-identical at both precisions, except OI-IO-01 and OI-IO-12 (owner D5).

Owner approval required before updating any qualification pin.
