# SoX DSD 2.0.5 plan

Status: planned, 2027-01-01. Base: the 2.0.4 development head on this branch. Version strings still read 2.0.2;
2.0.3 and 2.0.4 are not released yet. Row IDs refer to `docs/dsd/OUTSTANDING_ISSUES.md`.

## Rules for this round

- Standard precision stays the default. `--precision 64` stays opt-in.
- Everything that 2.0.4 accepts keeps its output bytes at both precisions and for every thread count, except the
  intended changes listed below.
- Each behaviour change gets a test that fails first.
- Memory admission charges every new buffer and worker. Nothing that 2.0.4 admits on ordinary jobs is refused.
- No timing cell may get more than 3% slower than 2.0.4, at either precision.
- Changes to pinned sources are recorded in `docs/dsd/amendments/ledger-2.0.5.tsv` and an Amendment 17 draft, on
  top of the Amendment 15 and 16 drafts.

## Decisions already made

- Binary64 `vol` and `fade` keep their rounding: the product is rounded once at the output. This differs from
  standard precision by at most 1 LSB of 32 bits.
- Binary64 does not become the default.

## Work, in order

0. Issues file: add OI-IO-16 and OI-IO-17, record the `vol`/`fade` decision in OI-PREC-01, set the 2.0.5 targets.
1. OI-IO-16: W64 float output (32 and 64 bit) cannot be read back by SoX DSD itself. The writer uses a
   WAVE_FORMAT_EXTENSIBLE header that libsndfile 1.2.2 refuses (64-bit) or reads as integers (32-bit). Affects DSD
   input at both precisions and PCM input at binary64. Fix the header and add a read-back test for every W64 format.
2. OI-IO-14: a Clang build cannot write FLAC from DSD (out-of-range double to integer conversion of an unknown
   length in `src/formats.c`).
   OI-IO-17: at binary64, an output type without a handler gives an internal "P05" message instead of SoX's
   "no handler for given file type".
3. OI-IO-13: a DSF stream on standard input that ends early must fail the same way on every route.
4. OI-EFF-01: five shaped dither filters (6, 7 or 8 coefficients) stop SoX with a failed assertion at low rates.
   Add the kernels and a test of every filter at every rate.
5. OI-IO-15: the `mul` writer pads after every block and starts from uninitialized encoder state.
6. Codec and build rows (2.0.x part): OI-IO-02 and OI-IO-08 (Vorbis and Opus channel order for 3 to 8 channels),
   OI-IO-03 and OI-IO-04 (seek test: Opus cases, and the Vorbis case that never runs), OI-IO-06 (rate substitution
   warning), OI-IO-07 (Opus `-C` message), OI-BLD-01 (`opusenc.h` check), OI-TST-02 (destinations check of an
   installed binary).
7. Memory admission: OI-W10-08, OI-W10-05, OI-W10-04, OI-W10-07, OI-W10-06, and the parts of OI-W10-14 that need no
   special hardware.
8. OI-LVL-01: qualify the DSD1024 default encoder at 0.5 with the current front end, then move it to unity gain with
   one documented warn-mode rule above 0.5 for all 2.0 encoders.
9. OI-W7-01 (race detection) only if an instrumented OpenMP runtime is available; OI-ARM-01 only if an aarch64 host
   or emulator is available. Otherwise they stay open for 2.0.6.
10. Final checks on the final head: `check-dsd`, `check-phase08` with the amendment drafts applied, the memory
    sweep, thread-identity tests against 2.0.4, and a shared-library build.

## Intended output changes in 2.0.5

W64 float headers (OI-IO-16), `mul` files (OI-IO-15), Vorbis and Opus channel order for 3 to 8 channels
(OI-IO-02, OI-IO-08), a cut DSF stream now fails (OI-IO-13), the DSD1024 default level after qualification
(OI-LVL-01), and the messages of OI-IO-06, OI-IO-07 and OI-IO-17.

## Not in 2.0.5

- OI-ISA-02 (restricted-ISA qualification), OI-PERF-04 (sustained-throughput campaign), OI-W10-11 (measured
  bounds on a workstation), OI-W8-01.
- OI-W10-09, OI-W10-10, OI-W10-12 (2.1).
- OI-PERF-05 and OI-PERF-06 stay open for the release timing; Amendments 15 and 16 stay drafts until release.
