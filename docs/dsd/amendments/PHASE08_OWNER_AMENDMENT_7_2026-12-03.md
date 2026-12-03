# SoX DSD binary64 Phase 08: owner amendment 7

**Status:** Decided by the owner on 2026-12-03. Signed by the owner on 2026-12-03. Prior amendments and sealed predecessor trees remain unchanged. Owner qualification applies to R5 at DSD256 only. This amendment does not represent release qualification.

## AM17. R5 DSD256 default, both PCM precisions

The owner commission dated 2026-12-02 selects `fe64aaaaeab60a3305f3beae325d8a5edf5fa44c929569d2811775e50e4ffd8f` as `encode.mastering.v4.dsd256`, with unity SACD gain, strict +/-0.5 admission, selected-profile warn ceiling and auto headroom. The previous v1 exact ID is development-selectable in legacy precision only and retains its 0.9/0.45 policy and warning. The existing 1.1.2 front end is unchanged. Binary64 DSD256 encoding and eligible DSD64/128-to-DSD256 transcodes use the same kernel; high-rate binary64 refusal text changes. Decoder, other encoders and sealed references stay unchanged. Isolated AVX2/POPCNT and portable objects use the original kernel source. A kernel failure is terminal and retains the existing failure-commit/cleanup rule.

Complete changed-file list:

- `Makefile.am`
- `docs/dsd/DSD_DESIGN.md`
- `docs/dsd/SDM256_R5_INTEGRATION.md`
- `docs/dsd/USING_SOX_DSD.md`
- `docs/dsd/amendments/PHASE08_OWNER_AMENDMENT_7_2026-12-03.md`
- `sox.1`
- `soxeffect_ng.7`
- `src/Makefile.am`
- `src/dsd.c`
- `src/dsd.h`
- `src/dsd_f64.c`
- `src/dsd_plan.c`
- `src/dsd_sdm256.c`
- `src/dsd_sdm256.h`
- `src/dsd_stats.c`
- `src/pcmdsd.c`
- `src/pcmdsd.h`
- `src/sdm256/avx2.c`
- `src/sdm256/fixed-gain.c`
- `src/sdm256/leader-fe64aaaaea.json`
- `src/sdm256/portable.c`
- `src/sox_ng.c`
- `test/Makefile.am`
- `tests/dsd/checks/test_passband_112.py`
- `tests/dsd/test_cli_usability.py`
- `tests/dsd/test_loud_encode.py`
- `tests/dsd/test_p10.c`
- `tests/dsd/test_p14.py`
- `tests/dsd/test_p15.py`
- `tests/dsd/test_plan.py`
- `tests/dsd/test_sdm12_binary64.py`
- `tests/dsd/test_sdm12_cli.py`
- `tests/dsd/test_sdm12_correction.py`
- `tests/dsd/test_sdm256_cli.py`
- `tests/dsd/test_sdm256_native.c`
- `tests/pcm64/qualification/immutable_reference_guard.py`

## AM18. Exact source identities

The following SHA-256 pairs extend the AM16 chain on the supplied `57c3a3daf` source tree. Every prior digest must match the previous authorized identity. New sources are pinned individually and the `src/sdm256/` directory membership is sealed. No changes to the AM6 draft or predecessor trees are authorized.

| Source | Predecessor SHA-256 | AM18 SHA-256 |
|---|---|---|
| `src/Makefile.am` | `7899f2e4974d8a403ef83db57dddaa8d47477b92da3f89ec84d805d35e385c43` | `ba5ccb4dd7989b6046d995e850289dcb7affe4c10132bbeff8d749bac858e80e` |
| `src/dsd.c` | `efde1c8eb8a642e527371ebd18dd01f2174a6ce8fd44cfa9fc013799c2b06935` | `64d1f6a0fe4ab0fdd75d7ce6192e3448da46abc7a241766b42c346dc921088f0` |
| `src/dsd.h` | `8d198898eb2dd465691e5cfc51436f8ec2f6f72709d1d495fe7ac2424b30f788` | `26f785a2284e42b8e1819858ee53fb770ede48d3476943f3ba6c126e58ac72a3` |
| `src/dsd_f64.c` | `2099bdcc891a34b4f5b1e11c5bf187c6a12127d0f11c7435e011ab12907ba04e` | `f65c943d2f0cf5c3af5d7fe6f08aa858cdb77890403eaca8611f7ac177473cc4` |
| `src/dsd_plan.c` | `e722b5e4960f247b3041b0dff09c15906d48ce8cd91867144bfa88611c063c4b` | `80350ba0f1080fac0becb64085b9358c2396735d108da1b629c69edd8e00545a` |
| `src/dsd_stats.c` | `eb568f09b9a8c30505c8ff9d4461690784a12b681f591187da3b1eed234fe6df` | `2aad1af53430eba5426f1b9fe2da247a9c23720d2ac94d67a50d24140f5bc948` |
| `src/pcmdsd.c` | `d91ca56ffe0d5b91702bca0d3949ae69cad86a1e14588432f107286a220b53d4` | `a37ca8621d0232b37569e161b71c3b3b4a988043a6b93da22bab200d43956d71` |
| `src/pcmdsd.h` | `c240bae7a89a33e91ba17e405647ae1f6ba5253286087d01fcff634c48cb4155` | `500f0d4f2027d2ceabd360f3dd0c94e95bf2a4c3b1e684321a5bdd03adc12ac8` |
| `src/sox_ng.c` | `d17ebe44b5fa514c2a5bb54a16ff5a3ebf6b395d8857570446b0923a2b9c7056` | `e0280b31c621777e2a26eb7eb535c6f0e2f6d83e250100d030e845d5188c2683` |
| `src/dsd_sdm256.c` | new | `4f41330f25467a66e11774dfad8ab97c9b0f1e8bd6827396c51d2cfe9aabd7cc` |
| `src/dsd_sdm256.h` | new | `24d1e5807dd7457578e04afccb9985aee222a6fb825980227ff04c490743067f` |
| `src/sdm256/avx2.c` | new | `18b0606bc3b1e9275bbef7339cac6f039e43febcb59536debf229c60ace1ef53` |
| `src/sdm256/fixed-gain.c` | new | `a7596d4a3d044d293a8117b923182af60f44733e284847d155b26c765e84a46f` |
| `src/sdm256/leader-fe64aaaaea.json` | new | `a0a897e886b0cd828597a07990bd3a43a0aa6c2ea045b60da4d2623747757564` |
| `src/sdm256/portable.c` | new | `1a1247c90c4fe3bd0df15679c62fd160036bf27309c614330702683765133b43` |

**Owner sign-off:** barstoolbluz (owner) Date: 2026-12-03
