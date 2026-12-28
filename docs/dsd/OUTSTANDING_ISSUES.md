# SoX DSD outstanding issues (deferred past 2.0.0)

Owner decision, 2026-12-27.

Work that is not done for 2.0.0 is not dropped. It is listed here and scheduled for
SoX DSD 2.0.1 and later minor or dot releases. An item in this file does not block
2.0.0. When work is deferred, add an entry here in the same commit that defers it.
When an item is done, mark it closed with the release and commit; do not delete it.

Each entry gives: what is missing, what a user sees today, the target release, and
what "done" means. Targets: 2.0.1 = next dot release; 2.0.x = a later dot release;
2.1 = next minor release (needs a design decision first).

## 1. W10 resource admission (frozen for 2.0.0 at P66)

W10 is the check, before and during a job, that there is enough memory and disk
space. A job that does not fit is refused with a clear error, before it writes
output, and with no partial output or temporary files left behind.

### What 2.0.0 covers

The DSD routes:

- native DSD encode, decode and transcode;
- legacy pcmdsd and AUTO;
- graph WAV output;
- the private resampler: coefficients, FFT cache, FIFOs and checkpoints;
- the P62 finish padding;
- format handles;
- the gain -n, repeat and reverse spools;
- the SDM7 and SDM12 controller stream-state allocations; the four donor worker allocations remain uncharged (OI-W10-00).

For these routes, memory is charged before allocation and disk space is reserved before it
is used. Limits: Linux only. The fixed 2 GiB reserve (P66) for thread stacks, thread-local
storage, allocator and kernel use is a chosen policy value, not a measured bound.

### What 2.0.0 does not cover

The routes below behave as sox_ng does. If memory or disk runs out during the job, SoX can
stop with an error, the operating system can end the process, and a partial output file can
remain. Normal use on a machine with enough memory and disk is not affected.

| ID | What is missing | User impact today | Target | Done when |
|---|---|---|---|---|
| OI-W10-00 | SDM7 (weighted, stagger, AVX2) and SDM12 speculative worker pools: four bounded allocations in frozen donor code (three fixed-size pool structs; the SDM12 per-call SpecWorker array, at most 3 entries) (`sdm12/r16/spec_scheduler.h`, `sdm7/stagger/overlap_simd.inc`, `sdm7/weighted/overlap_simd.inc`, `sdm7/avx2_fast/workers.inc`) are not charged. | Small, bounded memory not counted. | 2.0.1 (P67 disposition) | Charged through the ledger at the calling wrapper without editing frozen donor source, failing-first test, no numerical change. See P67 note below. |
| OI-W10-01 | FLAC, Ogg Vorbis, WavPack and other codec and format libraries: instance and internal allocations not charged; codec write, seek and flush paths not reserved. | Low in normal use; not measured. | 2.0.1 | Codec instance memory charged at the handler or refused before the job starts; codec output reserved. |
| OI-W10-02 | DSD header auto-detection and inputs with unknown file extensions: format detection allocates before the ledger starts. | Low in normal use; not measured. | 2.0.1 | Ledger active before format detection, or detection memory bounded and charged; input acquisition admitted. |
| OI-W10-03 | gain -n, repeat and reverse: effect private state not charged; no whole-job bound before start for known-length input (per-block reservation exists). | Medium for very long inputs. | 2.0.1 | Private state charged; known-length jobs admitted with a whole-job bound before start. |
| OI-W10-04 | Generic effects (delay, reverb, echo, FFT filters, spectrogram, statistics and others) in DSD jobs: private state and buffers not charged; side files and output length not reserved. | Depends on effect and settings. | 2.0.x | Each effect's memory charged or bounded before start; side files reserved. |
| OI-W10-05 | Other writers (AIFF, AU, raw, 8SVX per-channel temporary files and others): internal state not charged; file growth not reserved; cleanup after failure not guaranteed. | Partial file can remain after a full disk. | 2.0.x | Same reservation and cleanup as DSD and graph WAV output. |
| OI-W10-06 | Command line, playlists, effects files, report output, side files, plugin and registry setup, environment, file list, input probes, external processes (for example ffmpeg pipes): not charged; some allocate before the ledger starts. | Low. | 2.0.x | Charged or bounded; external process output reserved or refused. |
| OI-W10-07 | Multi-output jobs, effect restarts and non-regular outputs (pipes, devices): no whole-job budget; cleanup not universal. | Rare. | 2.0.x | Whole-job budget and cleanup for these cases. |
| OI-W10-08 | Retained charges: P66 format charges and output charges stay until the CLI exits. This is conservative; in long multi-file runs it can refuse a later step early. | Rare early refusal. | 2.0.x | Charges released at the end of each file's lifetime. |
| OI-W10-09 | SoX has no all-or-nothing output replace. If the output path changes during the job, SoX does not detect it. On failure SoX removes the output file it opened. A link that points to that file stays. | Rare. | 2.1 | Design decision on atomic output, then implementation. |
| OI-W10-10 | The ledger is active only in the CLI (sox_ng.c). Library use gets no memory or disk admission. | Library users only. | 2.1 | Library-level admission API, or documented caller contract. |
| OI-W10-11 | Measured bounds instead of the 2 GiB policy reserve: thread and OpenMP or codec worker counts (the 64-slot assumption is not enforced), thread stacks, thread-local storage, allocator overhead and retention, file cache and other kernel charges, cgroup v1 and hidden or remapped cgroup v2, disk metadata and quotas; physical low-memory and full-disk tests. | None in normal use. | 2.0.x (owner workstation) | Measured on the owner workstation; reserve set from measurements. |
| OI-W10-12 | Non-Linux systems (macOS, Windows, BSD): no reservation proof. | Unknown outside Linux. | 2.1 | Platform equivalents implemented and tested. |

P67 disposition (2026-12-27): OI-W10-00 is deferred under the owner's explicit
fallback. The three pool sizes and the SpecWorker size are private to frozen
donor translation units. An exact-size adapter outside the frozen membership
would need a separately reviewed compilation/link arrangement and tests of pool
replacement, handoff, failed creation and synchronous worker cleanup. The
current session established configured donor parity and corrected its build
defects; the allocation adapter and those failing-first tests were not completed.
No guessed sizes or silent worker disablement were introduced. Keep W10
frozen at P66 and preserve all worker routes. Target: 2.0.1.

Detail: p66/REPORT.md, route table and evidence/source-sites.tsv (lexical census of 1,992
candidate sites; 1,903 need route review, not 1,903 defects).

## 2. Other scope deferred by owner decision

| ID | What is deferred | Target | Done when |
|---|---|---|---|
| OI-IO-01 | Outputs written through libsndfile (W64, CAF and the other `sndfile.c` types) truncate to 24 bits where SoX's own writers round: `src/sndfile.c` passes 32-bit samples to `sf_write_int`, and libsndfile drops the low 8 bits. Without dither (a 24-bit DSD decode, or PCM with `-D`), about half the samples are 1 LSB lower than in WAV (measured: −1 to 0 LSB; 16-bit outputs, dithered first, match). Inherited from sox_ng; also in 1.1.x. Found in SoX DSD 1.1.5 testing (branch `sox_dsd-1.1.5`, a7fcf3aa9; 1.1.5 release notes, "Notes"). | 1.1.6 and 2.0.x | `sndfile.c` rounds and clips to the output precision before writing, as the WAV writer does; a 24-bit decode to W64 and CAF gives the samples of the same decode to WAV, in `check-dsd-destinations`. |
| OI-IO-02 | Vorbis and Opus with 3 to 8 channels: `vorbis.c` and `opus.c` write the channels in source order, but these codecs define their own order (Vorbis mapping; for 5.1: FL, FC, FR, BL, BR, LFE). With `--dsd-layout-loss warn`, a DSD 5.1 decode is written so that players assign other speakers to its channels (FFmpeg reads FR as centre, FC as right, LFE as rear left). PCM input has the same behaviour. Found in SoX DSD 1.1.5 review (Opus enabled in the flake's full package; 1.1.5 release notes, "Channel layout"). | 1.1.6 and 2.0.x | When the roles are known and form one of the Vorbis-mapping layouts, the writers reorder the channels into that order and the layout is carried without `--dsd-layout-loss warn`; otherwise the refusal stays. Checked with an external decoder's channel layout. |
| OI-IO-03 | `check-dsd` seek test (`tests/dsd/checks/test_seek.py`, probe `tests/dsd/native/test_seek_contract.c`) fails `optional-opus-2ch` and `optional-opus-long-buffered-2ch` in any build that writes Opus: it requires the samples after a seek to equal a sequential decode bit for bit, and opusfile documents that decoding after a seek may not return exactly the same values (pre-roll convergence). Measured: the seek position is exact; samples differ by at most 0.005 of full scale. Not a SoX defect. Known full-build failures of SoX DSD 1.1.5 (with `optional-wavpack-2ch`); the `checked` package has no Opus. Found when the flake's full package began to write Opus (1.1.5, 2bfbe2bfb). Owner decision 2026-12-27: release 1.1.5 with these as known failures. | 1.1.6 and 2.0.x | For Opus the probe checks the exact seek position and allows a bounded sample difference (smaller than the codec's own loss); both cases pass in the full build. |
| OI-IO-04 | The seek test never runs its Vorbis case: `tests/dsd/checks/test_seek.py` (2.0.0: `tests/dsd/test_seek.py`) requires `HAVE_VORBIS`, `HAVE_VORBISENC` or `HAVE_VORBISFILE`, but configure defines `HAVE_OGG_VORBIS`, so it reports Vorbis as unrun in every build. Vorbis seeking has never been checked by this test. Found in SoX DSD 1.1.5 testing and review (branch `sox_dsd-1.1.5`, db963012c). | 1.1.6 and 2.0.x | The case runs whenever configure defines `HAVE_OGG_VORBIS`, and it passes, or its failure has its own entry. |
| OI-IO-05 | Known failure `optional-wavpack-2ch` of every full build (WavPack 5.9.0; also in 1.1.3 and 1.1.4): the seek probe reports "legal seek rejected at sample 1026". Cause not investigated. 2.0.0 (P68) changed `wavpack.c` error handling (keeps the first error across read and seek callbacks; file length above 4 GiB); not known whether that fixes this case. Found in SoX DSD 1.1.5 testing and review (branch `sox_dsd-1.1.5`, db963012c). | 1.1.6; 2.0.x if present | Cause found and fixed in `wavpack.c` or in the test, and the case passes in a full build. |
| OI-IO-06 | Rate substitution for writers with a list of rates (MP3, MP2, Opus, CDDA): the warning is printed before an unrelated refusal (for example `-b 24` to MP3) and once per segment of a `--combine sequence`; with multiple outputs (`sox_multiple`) only the first segment decides the substituted rate. Cosmetic in normal use. Found in SoX DSD 1.1.5 testing and review (branch `sox_dsd-1.1.5`, db963012c). | 1.1.6; 2.0.x after the port | One warning per output, printed only when the conversion runs; each output of a multiple-output job gets its own substituted rate. |
| OI-IO-07 | `src/opus.c` reports an invalid `-C` bitrate as "per channel", but `OPUS_SET_BITRATE` sets the bitrate of the whole stream. Inherited from sox_ng. Found in SoX DSD 1.1.5 testing and review (branch `sox_dsd-1.1.5`, db963012c). | 1.1.6 and 2.0.x | Message and documentation name the bitrate the encoder applies. |
| OI-W8-01 | SDM-8 DSD64: only the principal policy `26eafadfd0b9b8b7` is qualified for 2.0.0. The other three R14 finalists (`bd35e54f81167ee3`, `2f62fb8080d74da3`, `0b5c2e63e950b34c`) stay internal and are not selectable as production defaults or public profiles, with no duration runs. | 2.0.x, if wanted | Owner decides; then qualified like the principal policy. |
| OI-ISA-01 | Clang builds: the optional DSD kernel AVX-512 tier (the tier that P13 checks). Clang 19 turns AVX-512F off when `-mno-fma` is also given, so configure leaves this tier out under Clang; AVX2 is then the highest DSD kernel tier in Clang builds. GCC builds keep it (configured P13 20/20 and XED, P67). The SDM12/R16 donor AVX-512 routes are separate and do not change. The P68 diagnostic flag set without `-mno-fma` is not adopted, because Clang then defines `__FMA__`. Owner decision after P68. | 2.0.1 | A Clang flag policy that gives the DSD kernel AVX-512 tier with no FMA instructions and no `__FMA__`-dependent code path, checked by configured P13 20/20 and XED decode under Clang. |
| OI-W7-01 | Expanded local race coverage: P69 configured GCC without OpenMP passed both actual pthread worker routes with a local topology fixture. The local Clang ThreadSanitizer runtime is not supplied and the OpenMP runtime is not ThreadSanitizer-instrumented. A local run cannot establish physical-core topology, OpenMP runtime race freedom or pinned compiler behavior. | 2.0.x (expanded local sanitizer/platform coverage) | Obtain a suitable instrumented runtime and independently validate the larger concurrency matrix. The separate real-topology and pinned W7 workstation checks remain 2.0.0 qualification work; this entry does not waive them. See P69 report and local ThreadSanitizer qualification commit ae1f908. |
| OI-ARM-01 | aarch64 gives other output than x86-64 in one `check-sdm-guard-policy` case: `rate -v` from 44.1 kHz to DSD128 differs by one 32-bit LSB in 2 of 22,579,200 samples, so the test fails on aarch64 and `nix build .#checked` fails on Apple silicon. Ruled out: floating-point contraction, the long double clock, the glibc FMA variants. Present since 1.1.3 at least; 2.0.0 not tested on aarch64. Reproducible with an aarch64 cross build under qemu (1.1.4 release notes, "aarch64 and macOS"). | 1.1.6; 2.0.x if present | Cause found; either the outputs match x86-64 or the test's expectation is changed with a stated bound; `.#checked` builds on aarch64. |
| OI-BLD-01 | `configure.ac` defines `HAVE_OPUSENC` from a library check (`opus_encoder_create` in -lopusenc) and never checks for `opusenc.h`, so a system with the library but without its include directory fails to compile `opus.c` instead of building without Opus writing. Inherited from sox_ng. Found in SoX DSD 1.1.5 testing and review (branch `sox_dsd-1.1.5`, db963012c). | 1.1.6 and 2.0.x | configure checks the header with the same include paths it uses for `opusfile.h` and leaves `HAVE_OPUSENC` undefined if it is missing. |
| OI-TST-01 | `tests/dsd/checks/test_p10.py` (lines 4 and 76 at 1.1.5) still says the candidate uses "GNU link-time wrappers"; since 1.1.4 it links a renamed copy instead. Text only. | 1.1.6 | The text describes the current candidate. |
| OI-TST-02 | `check-dsd-destinations` (1.1.5) requires that codecs named in `soxconfig.h` beside the binary are writable; for an installed binary there is no `soxconfig.h`, so the check passes without checking anything. Found in SoX DSD 1.1.5 testing and review (branch `sox_dsd-1.1.5`, db963012c). | 1.1.6; 2.0.x after the port | The required codecs can also be given on the command line, and the release runs (Nix full package) give them. |

| OI-W2-01 | P71 historical T2 interior differences caused by owner patch 01 (7381f017): leading continuation shifted the overlap-save FFT grid. Fixed locally by 4da7ec470629ddcb75e8eb151ad034da9ba9d7fe: all 12 original and three new decode interiors match R15 exactly, without expanding the edge zone. Pinned T2 and the proposed exact overlay remain pending owner review. | Closed locally for 2.0.0; T2 pending | Original failing regression and EDGE.tsv pass outside their original source-derived bounds. |
| OI-W2-01 (1.1.x) | SoX DSD 1.1.4 and 1.1.5 carry the same three interior differences; 2.0.0 fix 4da7ec470629ddcb75e8eb151ad034da9ba9d7fe. No maintenance-branch work authorized here. | 1.1.6 | Port the exact fix and qualify against the original R15 comparator. |
| OI-W2-02 | Check encode and transcode PCM at the modulator input outside the source-derived edge zone. A leading edge change affects later modulator state, so DSD byte equality is not the test. P73 reproduces exact-word interior differences on short DSD64 to DSD256 in both precisions (test_transcode_admitted_interior.py), despite exact binary64 direct decoder interior at 88200 Hz. P74 measured all five affected original transcodes: every changed FFT output has a changed input in that block, with no unexplained FIR, gain or clip change, and zero decoder interior changes. A test-only numeric-zero decoder boundary reproduces the entire R15 decoded and admitted streams in all ten channels, but removes required continuation. P75 carries a head-computed numeric-zero reference through paired finite SRC, FIR, gain/clip and AUTO scan for the measured identity-decoder DSD256 composite paths. The adjacent implicit legacy effects graph retains its original int32 conversion. All ten formerly defective channels pass at the original bounds, and all 114 prior passing channel rows pass. The existing failing test passes in both precisions. Paired SRC accepts only supported power-of-two interpolation; nonidentity decoder SRC and nonadjacent int32 graphs are outside this local transcode qualification. | Closed locally for the original T2 comparison scope; owner T2/overlay review pending | Exact comparator and unchanged interior modulator-input samples on the relevant routes. |
| OI-W2-03 | The legacy guard-policy explicit dither case through rate -v differs from its historical digest in both normal SSE2 and forced portable local GCC 14.2 builds after patch 05. Direct legacy cases agree with their historical references. P73 local R15 reproduces the historical short digest and all three long digests with the original fixture generation. Both full-path and shared-fixture long comparisons (nine cases each) show zero interior changes; head host and no-FMA match exactly. Remaining invalid-policy cases pass. Proposed digests await owner decision; no expected digest changed. | 2.0.0 review | Isolate the rate-path difference and complete the guard-policy check without changing an expected digest absent owner approval. |
| OI-LVL-01 | Level policy of `encode.mastering.v2.dsd1024` (the DSD1024 default at standard precision): it still uses the 1.1.x-era 0.9 gain and 0.45 warn-clip ceiling (`src/pcmdsd.c` profiles and `lsx_pcmdsd_profile_clip_ceiling`). Owner policy (2026-12-27): SoX DSD 2.0 encoders use unity gain; legacy (v1 replay) encoders keep the cut. Its stability qualification (P21, 2026-10-23) used the old front end and level policy and has not been retested with the 1.1.2 front end. Also open: at unity gain in warn mode, binary64 DSD1024 (SDM1024) refuses input above 0.5 while the DSD64/128/256 defaults clip it with a warning. DSD512 is handled for 2.0.0 by the port of the R15 encoder `encode.mastering.v3.dsd512` (unity gain). Owner decision 2026-12-27: keep v2.dsd1024 as-is for 2.0.0. Effect: standard-precision DSD1024 output is about 0.9 dB lower than unity gain. | 2.0.x | v2.dsd1024 (or a new 2.0 DSD1024 encoder) uses unity gain and a 0.5 ceiling after stability qualification at 0.5 with the current front end; one documented warn-mode rule above 0.5 for all 2.0 encoders. |

## 3. How to add an entry

Use the next free ID in the area (for example OI-W2-01, OI-ISA-02, OI-AM3-01). Give what is
missing, user impact, target and "done when". Name the report and commit that deferred it.
