# SoX DSD binary64 Phase 08: owner amendment 8

**Status:** owner decision 2026-12-27. Prior amendments and sealed predecessor trees remain unchanged. Owner qualification applies to R15 at DSD512 only; integration/release qualification remains separately evidenced.

## AM19. R15 DSD512 default, both PCM precisions

The owner selects controller `1179bb1a7061a6d95d37e3551d6c11be0038067f95a5cbb86b89468d9e4b61c1` as `encode.mastering.v3.dsd512`, with the existing 1.1.2 front end, unity SACD gain, exact +/-0.5 admission and selected-profile warning/auto-headroom ceiling. The previous v2 exact ID remains development-selectable in default precision only with its 0.9/0.45 policy, guards and warning. Both PCM routes use the four isolated, strict binary64 controller tiers; no fallback or recovery on controller failure. DSD1024 and other encoders remain unchanged. The four native spectral exceptions are recorded in `docs/dsd/SDM512_R15_INTEGRATION.md`.

Complete changed-file list:

- `Makefile.am`
- `configure.ac`
- `docs/dsd/DSD_DESIGN.md`
- `docs/dsd/SDM512_R15_INTEGRATION.md`
- `docs/dsd/USING_SOX_DSD.md`
- `docs/dsd/amendments/PHASE08_OWNER_AMENDMENT_8_2026-12-03.md`
- `sox.1`
- `soxeffect_ng.7`
- `src/Makefile.am`
- `src/dsd.c`
- `src/dsd.h`
- `src/dsd_plan.c`
- `src/dsd_sdm512.c`
- `src/dsd_sdm512.h`
- `src/dsd_stats.c`
- `src/pcmdsd.c`
- `src/pcmdsd.h`
- `src/sdm512/1179bb1a7061a6d95d37e3551d6c11be0038067f95a5cbb86b89468d9e4b61c1.beam`
- `src/sdm512/1179bb1a7061a6d95d37e3551d6c11be0038067f95a5cbb86b89468d9e4b61c1.json`
- `src/sdm512/avx.c`
- `src/sdm512/avx2.c`
- `src/sdm512/avx512.c`
- `src/sdm512/config-data.h`
- `src/sdm512/generate-config.py`
- `src/sdm512/lower-tier.h`
- `src/sdm512/portable.c`
- `src/sdm512/reference/beam.c`
- `src/sdm512/reference/beam_block.h`
- `src/sdm512/reference/beam_rankset.h`
- `src/sdm512/reference/beam_soa.h`
- `src/sdm512/reference/native.c`
- `src/sdm512/reference/r15_select.h`
- `src/sdm512/reference/r7_factor.h`
- `src/sdm512/reference/r7_factor_soa.h`
- `src/sdm512/reference/r8_factor_topk.h`
- `src/sox_ng.c`
- `test/Makefile.am`
- `tests/dsd/checks/test_passband_112.py`
- `tests/dsd/sdm512_native_driver.c`
- `tests/dsd/test_cli_usability.py`
- `tests/dsd/test_loud_encode.py`
- `tests/dsd/test_p10.c`
- `tests/dsd/test_plan.py`
- `tests/dsd/test_sdm12_binary64.py`
- `tests/dsd/test_sdm12_cli.py`
- `tests/dsd/test_sdm12_correction.py`
- `tests/dsd/test_sdm256_cli.py`
- `tests/dsd/test_sdm512_cli.py`
- `tests/pcm64/qualification/immutable_reference_guard.py`

## AM20. Exact source identities

The prior identities extend the AM18 chain on the supplied f6a93a141 redacted tree. New controller sources are pinned individually; `src/sdm512/` membership is sealed. No edits to the Amendment 6 draft, signed Amendment 7, or predecessor reference trees are authorized.

| Source | Predecessor SHA-256 | AM20 SHA-256 |
|---|---|---|
| `configure.ac` | R15 line; 2.0.0 identities in TREES | R15 line; 2.0.0 identities in TREES |
| `src/Makefile.am` | R15 line; 2.0.0 identities in TREES | R15 line; 2.0.0 identities in TREES |
| `src/dsd.c` | R15 line; 2.0.0 identities in TREES | R15 line; 2.0.0 identities in TREES |
| `src/dsd.h` | R15 line; 2.0.0 identities in TREES | R15 line; 2.0.0 identities in TREES |
| `src/dsd_plan.c` | R15 line; 2.0.0 identities in TREES | R15 line; 2.0.0 identities in TREES |
| `src/dsd_stats.c` | R15 line; 2.0.0 identities in TREES | R15 line; 2.0.0 identities in TREES |
| `src/pcmdsd.c` | R15 line; 2.0.0 identities in TREES | R15 line; 2.0.0 identities in TREES |
| `src/pcmdsd.h` | R15 line; 2.0.0 identities in TREES | R15 line; 2.0.0 identities in TREES |
| `src/sox_ng.c` | R15 line; 2.0.0 identities in TREES | R15 line; 2.0.0 identities in TREES |
| `src/dsd_sdm512.c` | new | `68e75be2fe2180cb5ebb9d7180c25ce5aa18982b39abd41986d4a46a04a1af5b` |
| `src/dsd_sdm512.h` | new | `d00411f04682268c343859c997eb885d6f15e4f9bb81b4b987f3ab6761d649e2` |
| `src/sdm512/1179bb1a7061a6d95d37e3551d6c11be0038067f95a5cbb86b89468d9e4b61c1.beam` | new | `dd8492b9f984e781bf695ee31c1bf3e13bd7f6f45a24fb4bfc6cd3672b9306e9` |
| `src/sdm512/1179bb1a7061a6d95d37e3551d6c11be0038067f95a5cbb86b89468d9e4b61c1.json` | new | `eedd21187e4d98c32f4d1ec4bd4a3a0b757baccce5acaa6e591ba5b689edfa0e` |
| `src/sdm512/avx.c` | new | `1aac4edb299ddf7ec968ec45cc8ca3d49713e8a28580d31bd0c0cc90ff59976e` |
| `src/sdm512/avx2.c` | new | `d8be7951e312be5c3934defa07df60b9709e4567c099188603aa502448a3ba18` |
| `src/sdm512/avx512.c` | new | `6bb1eeb5fa36d59eed21e375d079c3acc1221a551598654ce441d9c6aac56bf3` |
| `src/sdm512/config-data.h` | new | `ed40f0a05fb37cda68673a15ffa7b699d53426f02eee9e82356b536f9d6d1f47` |
| `src/sdm512/generate-config.py` | new | `894ead21add0d6c86c057d1ddcb663e746e8e3be5461df072ab63f618efe5934` |
| `src/sdm512/lower-tier.h` | new | `79b879c473821a2e736cfe0ef067ee9dc2f90500644f92735097796859a92f1c` |
| `src/sdm512/portable.c` | new | `7a1c3f176255de9fc70ebc4137238f5fa6b054181b5380b4663b370ce4a0b0d1` |
| `src/sdm512/reference/beam.c` | new | `8963e503058526ef9f522286739969d36c606b071555efe6373ffc23094a977c` |
| `src/sdm512/reference/beam_block.h` | new | `79477fa921ab6f5933a243993959f98b609bf90ce7472ce68272c675b7f97102` |
| `src/sdm512/reference/beam_rankset.h` | new | `212dff2db70328e0e9c60be977c592f3ab769b6000cc56f1de108d9bee934bd3` |
| `src/sdm512/reference/beam_soa.h` | new | `920c5f2df6d1b2a637a4b258e1d6d040dd66a268c9464da3d3493394af6c6ab9` |
| `src/sdm512/reference/native.c` | new | `c0fd529474167b836dc91fe8840a3531fef95990cc5bab3bb3707626805cb470` |
| `src/sdm512/reference/r15_select.h` | new | `53742a01ceaadf8a7468ae2404ec017df5281dfb9174b7a544beb4bbfd4671b6` |
| `src/sdm512/reference/r7_factor.h` | new | `d1d36bf2542e908b04fbf9a556ea199181fea89d252ae23d1bc614e96dfd3935` |
| `src/sdm512/reference/r7_factor_soa.h` | new | `62a9594ed41861cfe20bdee47913d4b3e71eaa9b98971f5990a3e63a2b7b9dd7` |
| `src/sdm512/reference/r8_factor_topk.h` | new | `79d9da91b179d94cf5418575fd7e0b556b99b14fd6673e8a0174359e63ea5c65` |


