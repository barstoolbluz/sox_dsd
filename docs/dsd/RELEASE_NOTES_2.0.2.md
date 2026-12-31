# SoX DSD 2.0.2 release notes

SoX DSD 2.0.2 is the second dot release of the 2.0 line. It follows
[2.0.1](RELEASE_NOTES_2.0.1.md) and keeps its behaviour, defaults and output
except where this file says otherwise. Audio output is byte-identical to
2.0.1. Upstream base: sox_ng 14.8.1 (`SOX_DSD_UPSTREAM_BASE` in `configure.ac`).

    sox:      SoX DSD v2.0.2

The issue IDs below are rows in [OUTSTANDING_ISSUES.md](OUTSTANDING_ISSUES.md),
which records the scope, the tests and what remains open for each one.

## Changes

* **Threaded binary64.** With `--precision 64 --multi-threaded`, native DSD
  encode, decode and transcode use a team of worker threads, up to
  `OMP_NUM_THREADS` and the permitted CPUs. Encode runs two tasks per
  channel (front end and modulator; the DSD1024 stereo controller modulates
  both channels in one task), decode one decoder per channel. Speculative
  SDM-7 and SDM-12 workers then use a separate physical-core group per
  channel. The experimental W7 front end is removed. The output does not
  depend on the number of threads. A tight memory budget gives fewer
  threads, not a refusal; `-V3` prints the number in use (OI-PERF-03).
* **Faster DSD decode and encode.** Decode works in blocks instead of one
  call per bit and per frame, reads packed input for binary64, and computes
  several FIR outputs per pass in the unchanged scalar order. Encode removes
  per-sample loops from the front end (OI-PERF-01, OI-PERF-02). The binary64
  decoder now reads packed input by default; `SOX_DSD_PACKED_INPUT=0` turns
  it off (in 2.0.1 it was on only with `=1`). Owner timing pinned to 16
  cores (30 s stereo, best of 3), 2.0.2 time divided by 2.0.1 time:

  | | binary64, 16 threads, vs 2.0.1 standard, 16 threads | one thread, same precision |
  |---|---|---|
  | encode, DSD64 to DSD1024 | 0.39 to 0.69 | 0.87 to 0.95 |
  | decode, DSD64 to DSD1024 | 0.10 to 0.15 | 0.20 to 0.38 |

* **Existing output kept after a refusal.** On Linux, a memory-controlled DSD
  conversion that replaces an existing regular file writes a new file beside
  it and renames it over the old one at the end. If SoX refuses the job
  after it started (not enough memory or disk space), the old file stays as
  it was. Other failures and Ctrl-C still remove it, as in 2.0.1. Both files
  need disk space until the end, and other hard links to the old file keep
  the old content. If SoX cannot stage the file (for example, no write
  permission in the directory), it writes into the old file as before. Two
  memory refusals before the output opens that 2.0.1 ignored (exit status 0)
  now stop the job with exit status 2 (OI-W10-16). A failed `fdopen` of the
  staged file no longer removes the old file (OI-W10-17).
* **WavPack seek.** A seek to the exact end of a WavPack stream is accepted;
  `optional-wavpack-2ch` now passes (OI-IO-05).
* **Thread-safe messages.** The name of the message source is stored
  atomically, so concurrent effect workers can no longer give a message the
  wrong source name (OI-W7-02).
* **Tests.** New targets `check-dsd-fir-batch`, `check-dsd-f64-threads` and
  `check-dsd-late-refusal`. The long public rate case `705to48_high_long`
  compares 5,436 frames with an owner control made by sox_ng 14.8.0.1
  (OI-TST-13).

## Owner decisions for 2.0.2

* Phase 08 [owner amendment 14](amendments/PHASE08_OWNER_AMENDMENT_14_2026-12-31.md)
  approves the 2.0.2 identities of fifteen pinned source files and the
  release `configure.ac`.
* OI-PERF-01 and OI-PERF-03 are closed by owner timing. OI-PERF-02 parts
  (b) to (d) move to 2.0.3, the binary64 optimization release.
* A staged replacement is to keep the existing file on every failure,
  including Ctrl-C (OI-W10-17, 2.0.4).
* Standard-precision decode does not use threads (OI-PERF-05, 2.0.4).
* The remaining race-checker coverage (OI-W7-01) and the review points on
  worker-team error reports (OI-W7-03) move to 2.0.4.

## Known issues

* Open items: [OUTSTANDING_ISSUES.md](OUTSTANDING_ISSUES.md).
