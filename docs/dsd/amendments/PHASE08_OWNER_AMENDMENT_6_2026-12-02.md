# SoX DSD binary64 Phase 08: owner amendment 6

**Status:** Commission-authorized scope, 2026-12-02. Draft pending owner signature at acceptance. Prior signed amendments and sealed predecessor trees remain unchanged. No release qualification is asserted.

## AM15. SDM-7 R13-FP-01 DSD64 integration

The owner commission admits `sdm7` and `encode.sdm7.v1.dsd64` at DSD64 only, development-selectable with `qualified: false`. The default, existing encoder profiles, decoder and common binary64 front end remain unchanged. Unity SACD gain and the ±0.5 warn-and-clip ceiling apply to both routes. Kernel failure aborts encoding; no recovery or reset. The corrected R13 sources, isolated AVX2 and portable tiers, bounded stream adapter, worker policy, tests and documentation are within scope. Non-AVX-512 worker requests provisionally run serially; the owner retains the decision. Final partial blocks use the true remainder as horizon, without padding.

Complete changed-file list:

- `Makefile.am`
- `configure.ac`
- `docs/dsd/SDM7_R13_INTEGRATION.md`
- `docs/dsd/USING_SOX_DSD.md`
- `docs/dsd/amendments/PHASE08_OWNER_AMENDMENT_6_2026-12-02.md`
- `sox.1`
- `soxeffect_ng.7`
- `src/Makefile.am`
- `src/dsd.c`
- `src/dsd.h`
- `src/dsd_plan.c`
- `src/dsd_sdm7.c`
- `src/dsd_sdm7.h`
- `src/dsd_stats.c`
- `src/pcmdsd.c`
- `src/pcmdsd.h`
- `src/sdm7/avx2.c`
- `src/sdm7/avx2/overlap_simd.inc`
- `src/sdm7/common/adaptive-driver.c`
- `src/sdm7/common/block.h`
- `src/sdm7/common/overlap.h`
- `src/sdm7/common/overlap.inc`
- `src/sdm7/common/pinned.inc`
- `src/sdm7/common/predict.h`
- `src/sdm7/common/rank_direct.inc`
- `src/sdm7/common/rank_lyap.inc`
- `src/sdm7/common/sdm7.c`
- `src/sdm7/common/sdm7.h`
- `src/sdm7/common/viability.h`
- `src/sdm7/common/viability_fast.inc`
- `src/sdm7/portable.c`
- `src/sdm7/serial.c`
- `src/sdm7/serial/overlap_simd.inc`
- `src/sdm7/stagger.c`
- `src/sdm7/stagger/overlap_simd.inc`
- `src/sdm7/weighted.c`
- `src/sdm7/weighted/overlap_simd.inc`
- `src/sox_ng.c`
- `test/Makefile.am`
- `tests/dsd/test_sdm7_integration.py`
- `tests/dsd/test_sdm7_native.c`
- `tests/dsd/test_sdm7_partial_reference.py`
- `tests/dsd/test_sdm7_reference.py`
- `tests/dsd/test_sdm7_receipts.py`
- `tests/pcm64/qualification/immutable_reference_guard.py`

## AM16. Exact authorized scope for the guard

All prior pin chains and predecessor objects remain in force.

| Path | Prior SHA-256 | Amendment 6 SHA-256 |
|---|---|---|
| `configure.ac` | `6d50ccb5f9f803da9659f24255712402d3b1ae1038ad44d66f5c4e3ad62d9490` | `4f6274c125aabcd36e0c5027f40289d7b6dd875d15b8c580e134e2b9aba07c4f` |
| `src/Makefile.am` | `3e2bc04d6ddfe320185464ace749d2399809bce919e114f27a0842abb071b08c` | `7899f2e4974d8a403ef83db57dddaa8d47477b92da3f89ec84d805d35e385c43` |
| `src/dsd.c` | `bad7d1a12abc057798fa0ce79687a9729bd180e5ba8201e81a8e33f38e672aa9` | `efde1c8eb8a642e527371ebd18dd01f2174a6ce8fd44cfa9fc013799c2b06935` |
| `src/dsd.h` | `b8399b86b9ab3ce06ba712571aa61ec480983b5dc6fd78b8ada779b42c1f00c3` | `8d198898eb2dd465691e5cfc51436f8ec2f6f72709d1d495fe7ac2424b30f788` |
| `src/dsd_plan.c` | `9e3adecc3bedcf61048d5977ae9039c5383909474b48e37309e6e7ee42757032` | `e722b5e4960f247b3041b0dff09c15906d48ce8cd91867144bfa88611c063c4b` |
| `src/dsd_stats.c` | `f7fc71241debbcae650f697557d7964d030015e9caa315f91eb347126952faa0` | `eb568f09b9a8c30505c8ff9d4461690784a12b681f591187da3b1eed234fe6df` |
| `src/pcmdsd.c` | `a9b173075572c07b646afc9374a91a90d4ea12385695efc03978fcddb8c45f42` | `d91ca56ffe0d5b91702bca0d3949ae69cad86a1e14588432f107286a220b53d4` |
| `src/pcmdsd.h` | `84f2bde91483a3e1404d7a3e4c2d22138dae5c791f72d0e996d750a4a0190774` | `c240bae7a89a33e91ba17e405647ae1f6ba5253286087d01fcff634c48cb4155` |
| `src/sox_ng.c` | `e907ea05cb48e4fa140c8aec037bb60bf6f13e85b2bb1e9d974552283fd17569` | `d17ebe44b5fa514c2a5bb54a16ff5a3ebf6b395d8857570446b0923a2b9c7056` |

The new kernel directory membership and both stream adapter files are pinned:

| Path | SHA-256 |
|---|---|
| `src/dsd_sdm7.c` | `5c0f6f31d64a78e88f7a6e89a5a7af96859ec87bf899111a12501860827abff7` |
| `src/dsd_sdm7.h` | `f6a60af02a45e0fecbae87fef15cf7ddac8988f7a3b80615959ea992a4f3b187` |
| `src/sdm7/avx2.c` | `131a9353a538a0bc023a1de5a415d3ddf94be1d8f3931bd47c56f1a62792467b` |
| `src/sdm7/avx2/overlap_simd.inc` | `889aa6284a6d6161c88cd4fc8f0bcd13aa15ba7fe32ee7725d24de26d29b9324` |
| `src/sdm7/common/adaptive-driver.c` | `649f16f96531d41616c275bb9a8e48e7c8b60c5d318710cf2df911ba02c8bfdf` |
| `src/sdm7/common/block.h` | `93762e0da2bb3d06e45e4a780ed9bb8f0a1688f6d78eb12d172ed82016f5d806` |
| `src/sdm7/common/overlap.h` | `e6fb5dcdf1fe8363bd974f8a172330f3414d6efeabb781c549d52c79a8e530a4` |
| `src/sdm7/common/overlap.inc` | `fb4eeb1e0b4efe7782abdd88d3d2e0551070dadff90f999ef0f222954bd3f84f` |
| `src/sdm7/common/pinned.inc` | `77ed6ef1b74c53fe53328938c58ea57b060aafb503f361e12db0612e3bc62aca` |
| `src/sdm7/common/predict.h` | `fd5ed0328365b96975fcebfb845e366baf8b99844fa20d3ecbd320f8d5362be9` |
| `src/sdm7/common/rank_direct.inc` | `8f07a6a41b8ef639567e77872a4d031bdbd5f0b8c32bb7d110f1704d42d97c2d` |
| `src/sdm7/common/rank_lyap.inc` | `cf87a589b5984a234c23538d265e3a6615adcc480228038f902d0a4f6655e701` |
| `src/sdm7/common/sdm7.c` | `1414503acaaef4ac41a76b1e2451a0b5aa23d7a553f2fa0cc48398f640ec5ab5` |
| `src/sdm7/common/sdm7.h` | `070cd41c77d04ce5492b88d7e52197a6a71486919dc593949fb9e1f838e07304` |
| `src/sdm7/common/viability.h` | `f7639924806537dfb06311b033e491e193cc7e10f79890596215d9575189215b` |
| `src/sdm7/common/viability_fast.inc` | `4cd3afd0fc1b18b604998fa7bbe648174dad83bef6269228402e4eb8f5baa1f1` |
| `src/sdm7/portable.c` | `63724f6553e993755c1da8ea9cc97e3556b70917e62d519bba0f429728c17cde` |
| `src/sdm7/serial.c` | `728040c7cc032b7844de6e3e6d1ae25e8a07c26260c1ad608d2a0147af83c020` |
| `src/sdm7/serial/overlap_simd.inc` | `9dd84782aeb586e59bbaf8f16f8db3185f8c1b1b98b4fb6f777f431a3005c726` |
| `src/sdm7/stagger.c` | `3dcf1c62f3a4c1d8b743497f373aa9f06136b1d71c09b23974e1348ae05788c4` |
| `src/sdm7/stagger/overlap_simd.inc` | `f8758628206ed44008a54275a6d63cefe2548fcf878b29fce7a2f49fd3a6597a` |
| `src/sdm7/weighted.c` | `97683b24947fea58d818d68b0c2abc5fb441c37f5dff3b25d10a0499fc13fef3` |
| `src/sdm7/weighted/overlap_simd.inc` | `887416c39a98319ecf0e50f5940e6c3107de4f93cc846e85ac19021b51e3345d` |

The guard pins this draft. The owner signs at acceptance and updates `AMENDMENT6_SHA256` only. Further production changes require separately approved scope.
