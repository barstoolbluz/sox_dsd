# SoX DSD binary64 Phase 08: owner amendment 5

**Status:** Decided by the owner on 2026-12-01. Signed by the owner on 2026-12-01. Prior signed amendments and their scopes remain unchanged. This amendment does not represent release qualification.

## AM13. SDM-10 R9 DSD64 integration

The owner commission admits `sdm10` and `encode.sdm10.v1.dsd64` at DSD64 only, qualified on the native R4 evidence and 240-entry corpus. The per-rate default, existing encoder profiles, decoder, common binary64 front end and level policy remain unchanged. Both precision routes use unity SACD gain and the ±0.5 warn-and-clip ceiling. Guard interventions retain guarded decisions, warn once per affected channel and appear as per-channel counts in the report. Sustained near-full-scale DC may be unstable (−0.4995 native DC first failed in second 419); the owner waives the 1800 s signed-DC soak and accepts the ultrasonic noise above 40 kHz.

The R4 `opt_auto` kernel is copied without byte changes, including its immutable tables. The integration adds only a selected profile, per-channel state, native block adapter, build, report/plan/help, tests and documentation. No new mathematical or front-end certificate is asserted. The following is the complete changed-file list for this integration:

- `Makefile.am`
- `docs/dsd/SDM10_R9_INTEGRATION.md`
- `docs/dsd/USING_SOX_DSD.md`
- `docs/dsd/amendments/PHASE08_OWNER_AMENDMENT_5_2026-12-01.md`
- `sox.1`
- `soxeffect_ng.7`
- `src/Makefile.am`
- `src/dsd.h`
- `src/dsd_plan.c`
- `src/dsd_stats.c`
- `src/pcmdsd.c`
- `src/pcmdsd.h`
- `src/sdm10/central4567.h`
- `src/sdm10/core_tables.h`
- `src/sdm10/dominance3.h`
- `src/sdm10/h8_tables.h`
- `src/sdm10/sdm10.c`
- `src/sdm10/sdm10.h`
- `src/sox_ng.c`
- `test/Makefile.am`
- `tests/dsd/test_sdm10_cli.py`
- `tests/dsd/test_sdm10_native.c`
- `tests/pcm64/qualification/immutable_reference_guard.py`

## AM14. Exact authorized scope for the guard

These pairs start at the current AM9 or AM12 identity and pin the SDM-10 integration bytes. All predecessor objects, earlier pins and sealed reference membership remain in force.

| Path | Prior SHA-256 | Amendment 5 SHA-256 |
|---|---|---|
| `src/Makefile.am` | `ea40f096acf0f2add177526cfabc2df7843e50164bb5d19563e125ce3ab7a36d` | `3e2bc04d6ddfe320185464ace749d2399809bce919e114f27a0842abb071b08c` |
| `src/dsd.h` | `3d101a48a5757c4c8e32d734f681cc4cb77c16d254b4ee436f3f2a3f5076f4cf` | `b8399b86b9ab3ce06ba712571aa61ec480983b5dc6fd78b8ada779b42c1f00c3` |
| `src/dsd_plan.c` | `e8533dc3653d8a164c983b3055a97d530f127df70aa22ba6868390912f36b9fe` | `9e3adecc3bedcf61048d5977ae9039c5383909474b48e37309e6e7ee42757032` |
| `src/dsd_stats.c` | `4db2ab834069b7a9ea8df73d2452ba995b6a85d9e98e5ae21e7e255ed43847b1` | `f7fc71241debbcae650f697557d7964d030015e9caa315f91eb347126952faa0` |
| `src/pcmdsd.c` | `60e0f3220e42a35b11e95beb4f66f5eff18fd520bf78ace00599a11e2d32fab0` | `a9b173075572c07b646afc9374a91a90d4ea12385695efc03978fcddb8c45f42` |
| `src/pcmdsd.h` | `1b72fbb72630d8c9799738491e35630924421ce8eaf4d97bec0067493de43e71` | `84f2bde91483a3e1404d7a3e4c2d22138dae5c791f72d0e996d750a4a0190774` |
| `src/sox_ng.c` | `42417ee07e53142d5389bdd3ee04a8a6997ab9feb05bd37a3a468d39ba7e6b06` | `e907ea05cb48e4fa140c8aec037bb60bf6f13e85b2bb1e9d974552283fd17569` |

The following frozen R4 production files are pinned individually and as an exact directory membership:

| Path | SHA-256 |
|---|---|
| `src/sdm10/central4567.h` | `6e154d373a183781a042d151bb22436ce23378b441cbcbd32f7372046d72c176` |
| `src/sdm10/core_tables.h` | `4c8dacd103e52cbcf6e6391db91dddf06a52fcc7400968c338ce8649f72dac67` |
| `src/sdm10/dominance3.h` | `257aafd599ccdc165541f3d09a55739130793b6b373859acbe40a942636d3330` |
| `src/sdm10/h8_tables.h` | `4ea499b4a157bdbb75ef342ec5e122be90422aa8545fb32cb51dcad9ab789a55` |
| `src/sdm10/sdm10.c` | `bc8d8b4dde15dfd6f8532f355511d8bebdcb032dacfab0c6039af0ed7856418c` |
| `src/sdm10/sdm10.h` | `c5c117b7791f40c383f7c3923c89725c536eade0ad01c5fae3dbddf6a6a0e7fc` |

The guard pins the exact bytes of this signed amendment (`AMENDMENT5_SHA256`). Any further source delta requires a separate approval.

**Owner sign-off:** barstoolbluz (owner) Date: 2026-12-01
