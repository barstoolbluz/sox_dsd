# SoX DSD binary64 Phase 08: owner amendment 4

**Status:** Draft for owner signature. The owner authorized these follow-ups to amendment 3 on 2026-12-01. This draft does not represent signed acceptance or release qualification.

This amendment adds to the signed owner decision record, amendments 1 and 2, and the signed amendment 3 (`docs/dsd/amendments/PHASE08_OWNER_AMENDMENT_3_2026-12-01.md`). All stay unchanged. It governs only the changes listed below, relative to the production bytes that amendment 3 pins (AM9).

## AM11. Binary64 route follow-ups

- **Gain source.** In warn mode, the default gain of the binary64 encode and transcode routes is the clip ceiling of the selected encoder profile divided by 0.5, and AUTO headroom measures against that same ceiling (`lsx_pcmdsd_profile_clip_ceiling`, through `lsx_dsd_f64_encode_headroom_gain`). This is the rule the legacy `pcmdsd` effect uses. Before, both routes took the ceiling of the rate's default profile. For every selectable profile today the two values are equal (0.5 at DSD64 and DSD128), so output does not change. `lsx_dsd_f64_headroom_gain` keeps the rate-default rule for its test caller (`tests/pcm64/headroom_probe.c`).
- **Failure detail.** When the composite encoder fails in binary64 encode, transcode or AUTO replay, the route also prints the first failed channel and its cause in the legacy wording: the SDM-12 R16 status, or the failure kind with native frame, coordinate, value and observed peak (and the minimum explicit attenuation for an interpolation overload). The existing first message is unchanged.
- **FFT cache after API use.** `init_fft_cache()` keeps an FFT cache that the `sox_dsd_*` API built before `sox_init()`; it no longer asserts. This completes the AM8 OpenMP lock fix. Output does not change.
- **Tests.** `tests/dsd/test_fft_cache_init.c` (run by `check-dsd-112`) decodes before, between and after `sox_init()`/`sox_quit()` and requires identical words. `tests/dsd/test_loud_encode.py` adds the binary64 strict refusal and its failure detail at DSD64 and DSD128. The D6 route check (`tests/pcm64/qualification/d6_route_bindings.py`) now requires the one warn-mode gain assignment in each binary64 route to be exactly `lsx_pcmdsd_profile_clip_ceiling(selected)/.5`, in place of `lsx_pcmdsd_default_warn_gain(...)`; its other conditions are unchanged.
- **Files.** Besides the four production files in AM12, the changes touch only `tests/dsd/test_fft_cache_init.c` (new), `tests/dsd/test_loud_encode.py`, `tests/pcm64/qualification/d6_route_bindings.py`, `tests/pcm64/qualification/immutable_reference_guard.py` (AM12 pins and this amendment's hash), `test/Makefile.am` (the new test program), `Makefile.am` (`check-dsd-112` runs it; this amendment and the test source are distributed) and this amendment.

## AM12. Exact approved scope for the guard

The following SHA-256 pairs pin the four production files that AM11 changes. The amendment 3 column is the AM9 post-port identity; the guard now requires the amendment 4 column for these files. Every other AM9 pin, the AM3 frozen encoder sources and all earlier pins stay in force.

| Path | Amendment 3 SHA-256 | Amendment 4 SHA-256 |
|---|---|---|
| `src/dsd_f64.c` | `1a7c7503addff79f613484dac73d17953bd77ed9ff791f9a5452727d69781bb0` | `2099bdcc891a34b4f5b1e11c5bf187c6a12127d0f11c7435e011ab12907ba04e` |
| `src/dsd_f64.h` | `1c4b79b4aa8320fd236c7e0ed9b930402255d9bcd50762d134ea9b9bf506992d` | `626e24f1b5611cf8a24656d4ec775f4e4fcdeffc8525af33023b02941c9aa247` |
| `src/effects_i_dsp.c` | `5dd57d49af33b36a27125e832ab992d9772893317cc71010410a95f76361c52d` | `a2191a5c0de6a3d84aa64876f990fd95d196e2663bf2cfc863676043a8450546` |
| `src/sox_ng.c` | `726b2bc6c7798f766f734f68c59ce45671755d189bc38d321a7d9f95603362e8` | `42417ee07e53142d5389bdd3ee04a8a6997ab9feb05bd37a3a468d39ba7e6b06` |

- The sealed `tests/pcm64/qualification/reference/` folder and the predecessor trees stay unchanged. No new reference oracle or release certificate is approved.
- The guard pins the exact bytes of this draft. At acceptance the owner signs below and updates only `AMENDMENT4_SHA256`; any further source delta requires a separate approval.

---

**Owner sign-off:** pending.
