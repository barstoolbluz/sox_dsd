# Phase 08 owner amendment 14 (2026-12-31): SoX DSD 2.0.2 pinned-source identities

## Owner decisions (verbatim)

- "approve amendment 14, accept the perf recommendations, log the decode finding"
- Release: "Release 2.0.2 now"; the `fdopen` defect: "Fix it now".

The final engineering head is P91 1fb951d06167172209a46f82ab672870f1c6c212
(tree f17c94946f18b71a2c03ac7d56ae53d92dce345f in the engineering history). Exported with its
history re-authored on top of the 2.0.1 release commit, it is 4632c7b4d. As amendments 12 and 13 did,
the release commit then changes `AC_INIT` in `configure.ac` to the release version; the
`configure.ac` row below is that file. The release commit also changes `src/formats.c`, which no
check pins (a failed `fdopen` of a staged output no longer removes the existing file).

## Scope

The 2.0.2 engineering work changed fifteen pinned files: twelve that the immutable guard
(`tests/pcm64/qualification/immutable_reference_guard.py`) pins by SHA-256 (nine in the AM3 source
table, `src/dsd_sdm7.c` and `src/dsd_sdm7.h` in the frozen SDM-7 table, `src/dsd_decode.c` in the AM1
source table) and three that `tests/pcm64/qualification/reference_cascade.py` pins (`src/rate.c` and
`src/rate_internal.h` in the certified encoder front end, `src/fft4g.c` in the exact W2 FFT source).
The pinned-source ledger `docs/dsd/amendments/ledger-2.0.2.tsv` (SHA-256
`ea013ef8eb5e116b2a4050c3ac92c73709b6fe5ce16c4dcb91fa6f96bf9207f0`) lists every commit that changed one of these files. Why each file changed: the
experimental W7 front end is replaced by worker teams (OI-PERF-03), per-sample work is removed from
decode and encode (OI-PERF-01/02; in `src/fft4g.c` the bit reversal swaps each complex word as one
unit), and `src/sox_ng.c` stages an output that replaces an existing file (OI-W10-16). Output is
byte-identical to 2.0.1. This amendment approves the final identities below and nothing else. It
changes nothing under `tests/pcm64/qualification/reference/`.

| File | Predecessor SHA-256 (2.0.1 release) | Approved SHA-256 (2.0.2) |
|---|---|---|
| `configure.ac` | `bb55f794a8e6422e4504c7455cf9636e4e4c030e94f45bb1cf99503a1d33c7f2` | `6bbe44b1fdd68f5833674d1f420adb99db4a0f997e942fc4ac24b62e2895f400` (release: `AC_INIT` 2.0.2) |
| `src/Makefile.am` | `89ded1a2203d753b54cd3c68a467c96e76f19ba074af2efdbae24d74dcec5333` | `ecfe3048e5be3e8dc90bb61c39474b5cf583e38d37f39fc71965769288d0aa2b` |
| `src/dsd_f64.c` | `b119748e74a9b4b8fb4c703ce00b3e1a7ce23e7396c4a6b515f62c85a8ba84eb` | `bb0615a39143f9aaac3797988902cfcd24ce988f9123a7c1e049fa99b47b1506` |
| `src/dsd_f64.h` | `e5711fd4d24707986fbc578bb59dc24c297f1f46e7912f5e2451266b3e6ecf76` | `36d6b5d8384dbbb39022fb454ff1db146d47d6ff9e298116832edd4976196900` |
| `src/dsd_sdm12.c` | `900675a4c12b547fd11fe303ed00ad7d91d6707c98cc1bce27271aaf85aa2079` | `302f0c09f899c8ade84810b50ceba379dcd47cdbdae24acfe6c0681a7336fb76` |
| `src/dsd_sdm12.h` | `88115f57a551cdd0aa48ca794eedb700e128c705bd733652686e3f6c5d59c492` | `2b88b83fd2612b5ef23d6e72917f57779991dee4ff4289a28d86490c5e927c4d` |
| `src/dsd_stats.c` | `6ed78074eaee63157fca0a991dbd4cfd943063a87b33096b889934f800551be2` | `d2f64f91ca16b151c3559214642b297c89ccf4f30d6a51bbd644fba76db6af67` |
| `src/pcmdsd.c` | `eb863a917784ad12cb867778034d3bb91519ea7eb7a81d9c8227f4df5d5cb0ac` | `29566c4b1b7e320a7d0ca79825aa8ac05d260a8ca4068945781c1bf40b853773` |
| `src/pcmdsd.h` | `f985a47746c52594febb21eaccbbda51d70796a22c30fad0f17070de84e83ea8` | `5c9d26101de3e56f3882292fe300f87f16c05ebb63111dc6d29d637c3d437e56` |
| `src/sox_ng.c` | `f1854c6f30ac339032815fbee73a68af6fb931a5196fd7f316116d0a9df0834c` | `1cb7e5c99ca7d29708ae364c393f395a5b937198d2a0cea43bbb3d67f1a97323` |
| `src/dsd_sdm7.c` | `8f38a31ee22a7636ee3aab52ef62ff3c2c2789c85ca2d5abf1e45257cf6f2638` | `0ff37f7ab6c60b6887e440d718f4c1fae42695bd0e36aaeb9a06fdb0e1fb891f` |
| `src/dsd_sdm7.h` | `19564152152197dd9d851ec94ef49b9cefe13d87d15e5ade0c01da68ed64a170` | `aae99d9e578daee093c95931c4758766d574d9052370a8bbd34855379034e7aa` |
| `src/dsd_decode.c` | `f6b8a3a1a1eb9590f6626d13b9e87e0003db2a28eb6e5aeeb15607525b61c867` | `fcf334f79c3f638425676f6a8067652b676ab90c1fcdbf819582e48099c40ac8` |
| `src/rate.c` | `602a850339e02731d80b3870c4b22953d5aeae31e2c851a0dce448c2e852b023` | `199e6b57fe15ce7a81a4411ee6612f68dba32a06e73c19d80f4bce9c53f2fb57` |
| `src/rate_internal.h` | `7bde31fd0df97774eb055e8b2539b06e4cc31b2d90e3d4a033a7eda73a53eb2f` | `ef284d1130cbc9ed27d49dc71720e558a724c057f5d41a76647db5ef256ac557` |
| `src/fft4g.c` | `eb34f4c63235e308b25c9c00e0aa0124db5130a8fc8f0d501590869b36bdb70c` | `206f04f23723d790a06c71002b514e7b2496e1f0ff99ac0ec2291354b100c047` |

The `configure.ac` row and the first nine file rows after it apply to the AM3 source table of the
immutable guard, `src/dsd_sdm7.c` and `src/dsd_sdm7.h` to its frozen SDM-7 table, `src/dsd_decode.c`
to its AM1 source table, and the last three rows to `reference_cascade.py`. A one-byte change to any
of these files still fails its check.

## Owner check of the engineering head (2026-12-31)

On the owner host, P91 restored exactly and built with FLAC, Ogg Vorbis, libsndfile and WavPack.
`make check` and 29 further check targets returned 0; `check-dsd` ran 64 steps with no failure.
`check-phase08` returned 0 with these identities applied as an uncommitted trial. The owner
memory-admission sweep (thirteen jobs, every limit from 8 to 128 MiB, absent and existing output)
ran 3,146 trials with no failure and no out-of-memory kill. The worker topology check passed 168 of
168 cases on 8 cores with both hardware threads. Owner timing (30 s stereo sine, best of 3, 16
threads) put binary64 at 0.10 to 0.69 of the 2.0.1 standard-precision time at DSD64 to DSD1024, with
output identical across both builds and 1 and 16 threads.
