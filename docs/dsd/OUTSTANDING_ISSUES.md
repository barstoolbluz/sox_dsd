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
| OI-W8-01 | SDM-8 DSD64: only the principal policy `26eafadfd0b9b8b7` is qualified for 2.0.0. The other three R14 finalists (`bd35e54f81167ee3`, `2f62fb8080d74da3`, `0b5c2e63e950b34c`) stay internal and are not selectable as production defaults or public profiles, with no duration runs. | 2.0.x, if wanted | Owner decides; then qualified like the principal policy. |
| OI-ISA-01 | Clang builds: the optional DSD kernel AVX-512 tier (the tier that P13 checks). Clang 19 turns AVX-512F off when `-mno-fma` is also given, so configure leaves this tier out under Clang; AVX2 is then the highest DSD kernel tier in Clang builds. GCC builds keep it (configured P13 20/20 and XED, P67). The SDM12/R16 donor AVX-512 routes are separate and do not change. The P68 diagnostic flag set without `-mno-fma` is not adopted, because Clang then defines `__FMA__`. Owner decision after P68. | 2.0.1 | A Clang flag policy that gives the DSD kernel AVX-512 tier with no FMA instructions and no `__FMA__`-dependent code path, checked by configured P13 20/20 and XED decode under Clang. |

| OI-W7-01 | Expanded local race coverage: P69 configured GCC without OpenMP passed both actual pthread worker routes with a local topology fixture. The local Clang TSan runtime is not supplied and the OpenMP runtime is not TSan-instrumented. A local run cannot establish physical-core topology, OpenMP runtime race freedom or pinned compiler behavior. | 2.0.x (expanded local sanitizer/platform coverage) | Obtain a suitable instrumented runtime and independently validate the larger concurrency matrix. The separate real-topology and pinned W7 workstation checks remain 2.0.0 qualification work; this entry does not waive them. See P69 report and local TSan qualification commit ae1f908. |

## 3. How to add an entry

Use the next free ID in the area (for example OI-W2-01, OI-ISA-02, OI-AM3-01). Give what is
missing, user impact, target and "done when". Name the report and commit that deferred it.
