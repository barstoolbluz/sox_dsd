# SoX DSD 2.0.1 release notes

SoX DSD 2.0.1 is the first dot release of the 2.0 line. It follows
[2.0.0](RELEASE_NOTES_2.0.0.md) and keeps its behaviour, defaults and output
except where this file says otherwise. Upstream base: sox_ng 14.8.1
(`SOX_DSD_UPSTREAM_BASE` in `configure.ac`).

    sox:      SoX DSD v2.0.1

The issue IDs below are rows in [OUTSTANDING_ISSUES.md](OUTSTANDING_ISSUES.md),
which records the scope, the tests and what remains open for each one.

## Changes

* **DSDIFF surround channels.** DFF channel IDs `LS` and `RS` are read as the
  SoX back-left and back-right roles (`BL`, `BR`), the conventional SoX
  layout. A 5.0 or 5.1 DFF decoded to PCM, or converted to DSF, gets the
  matching channel layout; DFF to DFF still writes `LS` and `RS` (OI-IO-09).
* **DST-compressed DSDIFF.** Decoding covers the general DST segment and
  mapping grammar and the Rice predictors at DSD64 to DSD256 with 1 to 6
  channels. In a stream with frame checksums (DSTC), each frame's CRC is
  checked before its audio is delivered; in the tests, corrupt and truncated
  DSTC streams stop with exit status 2 and leave no output file. Streams
  without frame checksums were not tested, and corruption that still decodes
  as valid DST cannot be detected without them (OI-IO-10).
* **W64 channel masks.** Named W64 speaker masks are kept, with extensible
  framing; PCM conversion through libsndfile is unchanged.
* **R15 DSD512 encoder.** The library input path applies the same nonfinite
  and envelope pre-checks as SDM-7 and SDM-12 before the controller, with the
  same failure classes and first bad frame. Output for admitted input is
  unchanged (OI-ENC-01).
* **Zero-spill reference lane.** `flanger` (contractive feedback), `tremolo`,
  `centercut` and one-band, no-delay `mcompand` are paired after a DSD
  decode. `--combine sequence` opens the lane for each segment. Clip counts
  and the `echo` saturation advisory now count only the continued words, so
  they match the same effect on the decoded PCM. The remaining unpaired
  effects keep their recorded dispositions (OI-W2-04, OI-W2-08).
  `centercut` no longer loses input when the output buffer splits a
  transform (OI-W2-07).
* **Memory admission.** DSD jobs are admitted against the memory that is
  available to them, including the limit of the process's own Linux cgroup
  v2 group, and the effects graph is built before the output file is opened.
  On the nine job types of the owner acceptance sweep (every limit from 8 to
  128 MiB), a job that cannot fit refuses with exit status 2 instead of being
  killed for lack of memory, and a refused job leaves an existing output file
  unchanged. Codec instances and output writes, auto-detected input, graph
  spool storage, effect private state and encoder worker pools are charged
  (OI-W10-00 to OI-W10-03, OI-W10-13, OI-W10-15). Still open: working-set
  bounds for other codecs, codec metadata, high channel counts and other
  platforms (OI-W10-14), measured reserve bounds (OI-W10-11), and the general
  pre-open proof, scheduled for 2.0.2 (OI-W10-16).
* **Repeatable output.** Building the effects graph before the output opens
  keeps the earlier order of random-number draws, including the Ogg Vorbis
  serial number. In the owner tests, `-R` output equalled the build before
  this change on nine routes, and equalled 2.0.0 on the three routes compared
  with it (DSD to Ogg Vorbis, WAV to Ogg Vorbis, WAV to 16-bit WAV).
* **Clang builds.** Clang can build the optional AVX-512 DSD kernel tier
  without FMA instructions (OI-ISA-01).
* **Tests.** `make check-dsd` runs every step and reports all failures
  together (OI-TST-03). Stale checks were corrected (OI-TST-04 to OI-TST-11),
  and public `rate` results are compared with authenticated controls
  outside the filter reach (OI-TST-12).

## Owner decisions for 2.0.1

* Phase 08 [owner amendment 13](amendments/PHASE08_OWNER_AMENDMENT_13_2026-12-30.md)
  approves the 2.0.1 identities of eight pinned source files.
* OI-W2-08: the proposed dispositions are accepted with no new option.
* OI-TST-12: the `705to48_high` control is shorter than its edge reach and
  compares no frames (UNRUN); a longer control is OI-TST-13, for 2.0.2.
* Speed work (OI-PERF-01, OI-PERF-02) moves to 2.0.2.

## Known issues

* `make check-dsd` fails `optional-wavpack-2ch` with WavPack 5.9.0, as in
  2.0.0 and 1.1.3 to 1.1.5 (OI-IO-05).
* Open items: [OUTSTANDING_ISSUES.md](OUTSTANDING_ISSUES.md).
