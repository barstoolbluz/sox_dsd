# SoX DSD 2.0.0 release notes

SoX DSD 2.0.0 is the first release of the Phase 08 binary64 line. The 1.1.x
release line (last release 1.1.5) is a separate line and continues as
maintenance. Upstream base: sox_ng 14.8.1 (`SOX_DSD_UPSTREAM_BASE` in
`configure.ac`).

`sox --version` now prints only the SoX DSD release:

    sox:      SoX DSD v2.0.0

## What 2.0.0 contains

The [README](../../README.md) and the [user guide](USING_SOX_DSD.md) describe
the behaviour in full. In short:

* **DSD rates.** DSD64 to DSD1024: native DSF and DSDIFF read and write, WSD
  read, and DoP transport. See the
  [P21 authorization record](amendments/P21_HIGH_RATE_ENABLEMENT_2026-10-23.md).
* **Decoding.** The unified `mastering` profile is the default; `wideband` is
  the only alternative. Decoder IDs are unversioned (for example
  `decode.mastering.dsd64`).
* **Encoding.** Default encoders: switched-resonator v3 at DSD64/128, R5 v4 at
  DSD256 ([SDM256_R5_INTEGRATION.md](SDM256_R5_INTEGRATION.md)), R15 v3 at
  DSD512 ([SDM512_R15_INTEGRATION.md](SDM512_R15_INTEGRATION.md)), v2 at
  standard-precision DSD1024 and SDM1024 at binary64 DSD1024
  ([SDM1024_INTEGRATION.md](SDM1024_INTEGRATION.md)). SDM-7, SDM-10 and
  SDM-12 are selectable DSD64 profiles.
* **binary64.** `--precision 64` is available for encode at every DSD rate.
* **Level policy.** Unity default gain with a 0.5 ceiling for the qualified
  modulators; the historical 0.9 gain and 0.45 ceiling only for the explicit
  v2 DSD512 profile, standard-precision DSD1024 and the DSD256 v1 replay
  profile ([PHASE01_OWNER_LEVEL_POLICY_2026-11-09.md](PHASE01_OWNER_LEVEL_POLICY_2026-11-09.md)).
  `--plan` and `--report` show the policy that applies.
* **Edges.** DSD decoding continues the signal across the start and end of a
  stream instead of padding with zeros, so a decode no longer clicks at the
  track boundaries.
* **Zero spill.** On the routes the contract covers, PCM outside a
  source-derived edge zone is word for word identical to the pre-edge-fix
  reference computation. Some effects after a DSD decode still run outside it
  (OI-W2-04 to OI-W2-06). See [ZERO_SPILL.md](ZERO_SPILL.md).
* **Memory admission.** A DSD job checks a memory budget before its large
  allocations and refuses when the budget is too small. The budget counts
  requested bytes, not resident memory, so very small cgroups can still end
  in an OOM kill (OI-W10-13; limits in OI-W10-01 to OI-W10-13).

## Qualification

Run by the owner with GCC 14.4.

* Official T2 workstation qualification, on development head P80 (whose
  production `src/` equals 2.0.0's apart from the version banner):
  four builds PORTFOLIO_PASS, 316/316 cases each (948/948 mode receipts),
  18/18 cross-build comparisons.

On the 2.0.0 release commit itself:

* `make check` and 26 further check targets pass on a static GCC 14.4 build.
  `check-dsd` has one known failure, `optional-wavpack-2ch` (OI-IO-05, also in
  1.1.3 to 1.1.5).
* `check-phase08` on a shared GCC 14.4 build:
  PASS_SCOPED_VALIDATION_WITH_OPEN_OWNER_GATES. The universal P2/P3/D6 proofs
  and the D16 unified reference approval stay open; the finite checks pass.
* The immutable reference guard passes (PASS_LOCKED_PREDECESSOR). The owner
  amendments that approve changes to pinned files are in
  [amendments/](amendments/); amendment 12 approves this release's version and
  banner change.

## Not in 2.0.0

These items were waived or deferred by owner decision. Each is an entry in
[OUTSTANDING_ISSUES.md](OUTSTANDING_ISSUES.md):

* The experimental multi-threaded binary64 encoder front end (W7) is not
  built; binary64 encode and decode do not speed up with `--multi-threaded`
  (OI-PERF-03). Its pinned workstation checks are waived for 2.0.0.
* Speed: the binary64 decode profiles and binary64 encode are slower than the
  earlier R7 development builds; DSD512 encode and standard-precision DSD1024
  encode on one thread are slower than real time (OI-PERF-01, OI-PERF-02). The sustained-throughput
  campaign on recorded music was not run for 2.0.0 (OI-PERF-04).
* Restricted-ISA qualification with CPU features removed at boot (OI-ISA-02).
* DFF 5.0/5.1 surround channels report role `unknown`; 2.0.1 reports `BL`/`BR`
  (OI-IO-09).

See [OUTSTANDING_ISSUES.md](OUTSTANDING_ISSUES.md) for every open item, with
its impact and target release.
