# SoX DSD binary64 Phase 08: owner amendment 3

**Status:** Draft for owner signature. The 2026-12-01 port commission authorizes the scope below (decisions 1–8). This draft does not represent signed acceptance or release qualification.

The signed decision record and Amendments 1 and 2 remain intact. This amendment governs only the specific port changes listed below, and the one pre-existing OpenMP fix named in AM8, relative to `5dc8650c0`.

## AM7. Selectable SDM-12 development profile

- Preserve the unified mastering/wideband decoder, existing per-rate encoder defaults, rate-specific gain, clip ceilings, 1.1.2 high-rate banks and their existing certificate/evidence status.
- Remove composite `legacy` and `experimental` selectors; keep low-level modulation unchanged. A single selector registry provides names, rate availability and help. Add SDM-8 (v3 at DSD64/128) and SDM-12 (`encode.sdm12.v1.dsd64`, DSD64 only). Exact IDs remain pinned; unsupported selections fail. SDM-12 uses frozen controller `dfeb6e98b0c3`, unity SACD gain, ±0.5 ceiling, and is explicitly selectable with `qualified: false` and pending release status. Shared front-end certificate scope is not a new modulator certificate.

## AM8. Shared native routes, worker policy and effect ownership

- Both existing precision routes use the selected composite profile; native binary64 encode and transcode (including AUTO replay) retain the existing bounded serial channel coordinator and native binary64 PCM. No DSD256+ binary64 admission or default precision change. Preserve CORE-MATH gain, level, clip policy, decoder and existing shapers. Serial channels reuse permitted cores; concurrent legacy channels partition cores. Default three speculative workers, range zero through three; warn once per affected channel on eligible-call shortfall and continue. An explicit worker request requires an SDM-12 encoder in the resolved graph; PCM-only routing must not bypass this validation (SDM12-B64-001).
- Initialise the shared FFT-cache OpenMP locks in `src/effects_i_dsp.c` once, on first use. Before this change only `sox_init()` initialised them, so the `sox_dsd_*` API and internal rate users that run without it used uninitialised locks; LLVM libomp faults on them (the Clang target recipe crashed `dsd_test_p07_reference` in `check-dsd-112` on `5dc8650c0` as well). This is a pre-existing defect, not part of the port. Output does not change.
- Port the accepted R16 adapter, ISA-isolated build and the C11 partial-channel-start unwind fix. Frozen R16 code is the accepted series verbatim. Plan/report metadata for SDM-12 and selector diagnostics reflect the selected profile. Tests and documentation describe these changes only.

## AM9. Exact approved implementation scope for the guard

The following SHA-256 pairs pin the specific pre-port and proposed post-port production bytes. A dash denotes a new file. The old signed reconstruction of `src/pcmdsd.c`, decoder table, `src/pcmdsd.h` and AM1 source identity remains checked against the corresponding pre-port digest. Every changed historical attestation source is individually pinned, not exempted from checking. These byte identities record the draft implementation, not a signature.

| Path | Pre-port SHA-256 | Port SHA-256 |
|---|---|---|
| `src/dsd.c` | `64c5ee3eaf91ab6632a4abcaf5c47ba3b9ced24176e93d421b6cc750b2ab774e` | `bad7d1a12abc057798fa0ce79687a9729bd180e5ba8201e81a8e33f38e672aa9` |
| `src/dsd.h` | `53beffb3acddda02f865e9a85cda9ef9b9218e4c4bc24e1b7f4a6aad31872ed8` | `3d101a48a5757c4c8e32d734f681cc4cb77c16d254b4ee436f3f2a3f5076f4cf` |
| `src/dsd_f64.c` | `c8e539cfde8d0d2b54f50cfc575c0e05e5f520d81b71251c10b856de8e177802` | `1a7c7503addff79f613484dac73d17953bd77ed9ff791f9a5452727d69781bb0` |
| `src/dsd_f64.h` | `70ba0637bc74736ec3edba800a05a6063f19edab73fd613c44cd8a833a7d0565` | `1c4b79b4aa8320fd236c7e0ed9b930402255d9bcd50762d134ea9b9bf506992d` |
| `src/dsd_plan.c` | `3c98e9e764c1e2e215ee4ce7113930232cbf6a20227e4fcb50ca7919c687a459` | `e8533dc3653d8a164c983b3055a97d530f127df70aa22ba6868390912f36b9fe` |
| `src/dsd_stats.c` | `347b2ce8bd81aaf9390f3f71b5ccb7b22a4f3d957d27cf040e5b99efbdb45c70` | `4db2ab834069b7a9ea8df73d2452ba995b6a85d9e98e5ae21e7e255ed43847b1` |
| `src/effects.c` | `7bad4560e2bfe6aae26cefbc0a2f05092fbcc3c68bbd10ea1e6fb00a4962a9d6` | `1546d7fb59ff5d4285010972240eb06b0917f1bf39fafe15337eab7f5fdffd30` |
| `src/effects_i_dsp.c` | `93c5b48101f5b66c0c407adb231c3e9a67ad440ed56c4ffcf5f23a881f27da67` | `5dd57d49af33b36a27125e832ab992d9772893317cc71010410a95f76361c52d` |
| `src/pcmdsd.c` | `ad7cd100187a654c93afe048a7986122581fc6bcca400d28f612a55e93629753` | `60e0f3220e42a35b11e95beb4f66f5eff18fd520bf78ace00599a11e2d32fab0` |
| `src/pcmdsd.h` | `ac5367ad6851004141c94a5f9d60c0d7c2f484e20deabd172ab2ba61d415e10e` | `1b72fbb72630d8c9799738491e35630924421ce8eaf4d97bec0067493de43e71` |
| `src/sox_ng.c` | `1d602fa14fd94845bad3040a41fc3b302dc777777e77dfe31a53e3bb2ba409bd` | `726b2bc6c7798f766f734f68c59ce45671755d189bc38d321a7d9f95603362e8` |
| `src/Makefile.am` | `57eab6ddf584559c1f1513c08df73e53211ef77d41462e4de412240cedd04f50` | `ea40f096acf0f2add177526cfabc2df7843e50164bb5d19563e125ce3ab7a36d` |
| `configure.ac` | `12ee61e184644cb274f1e4f53b70a7f644038c18c68bef006266e340a2d82107` | `6d50ccb5f9f803da9659f24255712402d3b1ae1038ad44d66f5c4e3ad62d9490` |
| `src/dsd_sdm12.c` | `-` | `03b31a0432551295961dc713d7b6768ed5012cb56a4b8cd246e3bbcce38c4c48` |
| `src/dsd_sdm12.h` | `-` | `2b88b83fd2612b5ef23d6e72917f57779991dee4ff4289a28d86490c5e927c4d` |

Frozen accepted R16 source SHA-256 identities (complete file membership):

- `src/sdm12/predictive/beam12.c`: `b459ac648b36703d9b22bd1b3ffe72be2d5908cda905b89ee70a4ba4b3bbb12f`
- `src/sdm12/predictive/beam12.h`: `aeaedb7b06413633c47c6f8d9f068b1139537a894192d004774cfe2606460644`
- `src/sdm12/r16/asm_hot.h`: `d23cb0db76ee795548e9f5e25c87a51192ccc2435f10912d631848729c2ba927`
- `src/sdm12/r16/beam12_gather.c`: `02636d944a0d45bd5d5c92a05ac4623c843ecb3d73bc74ed602460587e1f716d`
- `src/sdm12/r16/beam12_plan.c`: `7c7b5b9deb5766130d7898d32c3f3885daa40201cc7ab8dc20d7b0ea33b55d3c`
- `src/sdm12/r16/beam12_speculative.h`: `af8b9acdd61108723612fcb93be1555af3f60055a4931d42d680f8e9393d5323`
- `src/sdm12/r16/commit_batch.h`: `b9bacb3c1dbadfc8c8c3478155baca2d5f94802b2eff760617509b1d944aa9de`
- `src/sdm12/r16/dispatch.c`: `f43b52e1f9c0accd03be366ed15ee390bc48a041069d64b5a9ac4df7faf8b2b8`
- `src/sdm12/r16/exact_next.h`: `02dd078e1e08526af8f53462f0aaf9bee105e59065c65ca323244f4f06a2f7f2`
- `src/sdm12/r16/guard_schedule.h`: `460bff446ea780e0971844db106127315ba756941df09447ce6b6d9a246a8ec6`
- `src/sdm12/r16/packed_population.h`: `dc94e141b70d96536539ee217af4f68214df8d2371574dce5542474188ff5c2c`
- `src/sdm12/r16/physical_r.h`: `6eaa77998d2f6f50ff1ea444d523ce02328d62bc1fd5874a1d81d3f1d8d7eb09`
- `src/sdm12/r16/spec_scheduler.h`: `cd54950092283e1c492ee24097bb4ce2b5c7dc41786d999e3097405a08c646b7`
- `src/sdm12/r2/beam12_partial.c`: `1560e5a0380cfef340de6d6a830f7d0be07a4a1a2b3b48bd1c15ebf0697fa983`
- `src/sdm12/r3/beam12_optimized.c`: `0dc7bf57076c73a2dd36d3e81552d7443ff95d2c6807de0a649aaf0beb477377`
- `src/sdm12/r4/beam12_triangular.c`: `44f02556dd720dab8b61aa086916d763eeffbfab0bfb5c7bceeec25976083dad`
- `src/sdm12/r4/qr_tables.h`: `82a7185ff2c3f9c8892c29acac15037863d1fb32021e2388591246154e82253e`
- `src/sdm12/r5/beam12_rank9.c`: `4bf59998e424d57046594248d765b747fe649846333d002862670a9711a9155f`
- `src/sdm12/r5/rank_tables.h`: `a25f9219d043e7c2902ae6783da163c9540c0b1817a5157a0d2055c9e1fc6673`
- `src/sdm12/r6/beam12_rank6.c`: `54cddc4181e7079f21eec1f368113106dfc229abd8271aaee24555abbdc888f8`
- `src/sdm12/r6/rank6_tables.h`: `1d0253a1f9da3579abfd43e475f35954748a2f2105dd0eca53ae4b88262d49ea`
- `src/sdm12/r6/transposed.h`: `54692b5a236477d6eb0fa59498dd3d0b024629fe2754bb3150cfefcefb0b9133`
- `src/sdm12/r7/beam12_rank4.c`: `216bc40a0a801cc1b9409642a6fa02250add3e26afc4f3d6b979e3d1f284e4f6`
- `src/sdm12/r7/frozen.h`: `806a16af2b92730f23b3669518e2a33b2c7364c51b1a3bc141a2af633fc2670a`
- `src/sdm12/r7/rank4_tables.h`: `3febae3ae4168ad3454e4033b5a28e4ca6878b92e3ed604f141579d647e2eac6`
- `src/sdm12/r7/tail_transposed.h`: `d0d41d03fa5d0320979e699a1b4daa9a7a99cffbd00ba3050380f6a79f94f3d3`
- `src/sdm12/r8/beam12_fma.c`: `7253adfdda9d6ff08556b596b51b70101a80dac8f9259090ae3c5af2e8c068dc`

## AM10. References and owner signature

- The sealed `tests/pcm64/qualification/reference/` folder and predecessor trees `0c6e4628a1545c75f07bdecf1bb979732096875e` and `5acbc0d8dc554ce234e3b4fe5f2b62a890f94c6c` stay unchanged. Earlier approvals, immutable reference words, and unrelated source pins remain in force. No new reference oracle or release certificate is approved.
- The guard pins the exact bytes of this draft. At acceptance the owner signs below and updates only `AMENDMENT3_SHA256`; any further source delta requires a separate approval.

---

**Owner sign-off:** pending.
