# Phase 08 owner amendment 13 (2026-12-30): SoX DSD 2.0.1 pinned-source identities

## Owner decisions (verbatim)

- Approval of the Amendment 13 draft (eight paths, including `src/effects.c` and `src/rate.c`) at
  the final 2.0.1 engineering head: "yes".
- "accept both recommendations and start the 2.0.1 release export"

The final engineering head is P90 1e5f31fa15f2b205b40edf23b230631f4d05d061
(tree 1b5c00ef0c8157f9ba62067f8b744586bd0aa349 in the engineering history). Exported with its
history re-authored on top of the 2.0.0 release commit, it is a50547c6ca12 (tree
84926c4bb06e4b224fc5afa1ff3dfca19d7c2b54), which differs from the engineering tree only by the
restored test result files and eight redacted files. As amendment 12 did for 2.0.0, the
release commit then changes `AC_INIT` in `configure.ac` to the release version; the second
`configure.ac` identity below is that file.

## Scope

The 2.0.1 engineering work changed seven files that the immutable guard
(`tests/pcm64/qualification/immutable_reference_guard.py`) pins by SHA-256, and `src/rate.c`, which
the certified encoder front-end check in `tests/pcm64/qualification/reference_cascade.py` pins
(amendment 11). The pinned-source ledger `docs/dsd/amendments/ledger-2.0.1.tsv`
(SHA-256 `de7068e09d6bd18af502f9683db93cafc0a8b16ee49d451e59688697fbc32dd1`) lists every commit that
changed one of these files. This amendment approves the final identities below and nothing else. It
changes nothing under `tests/pcm64/qualification/reference/`.

| File | Predecessor SHA-256 (2.0.0 release) | Approved SHA-256 (2.0.1) |
|---|---|---|
| `configure.ac` | `3bf479f74fb9b04b3b7e70194cde6514256e60f87ca4964cc4f628fc607634cd` | `640722ae26eb4e13a538c2cbe2378ebd2c0314a3f18a919c451e867156cdaea0` (engineering head), `bb55f794a8e6422e4504c7455cf9636e4e4c030e94f45bb1cf99503a1d33c7f2` (release: `AC_INIT` 2.0.1) |
| `src/Makefile.am` | `1fcd9b8db63beebb02451f4cf2c7e8658f7d8dcc5cbb00f47c3919bf5b5ac1f9` | `89ded1a2203d753b54cd3c68a467c96e76f19ba074af2efdbae24d74dcec5333` |
| `src/dsd.h` | `1e65b5e664b64ab1d768d73212370b346013629cd94618e87e5d2925ecb66dca` | `93a05ef8d268477a8167b9d22dd5dd9bb246c915a0c83ec32c49c50789ff733b` |
| `src/dsd_f64.c` | `a078b85065bf8309faeb26c149302f54f9d751c477f7d3f615c9ebb134bd6dfe` | `b119748e74a9b4b8fb4c703ce00b3e1a7ce23e7396c4a6b515f62c85a8ba84eb` |
| `src/pcmdsd.c` | `bfe3bf1e243a2423027b9c52750e89c4d783c29d2fe89dd639d47ed9da08aee5` | `eb863a917784ad12cb867778034d3bb91519ea7eb7a81d9c8227f4df5d5cb0ac` |
| `src/sox_ng.c` | `e870beeb63cadeae5247f61d4891744743b6e46aab1e1a90d2a615ba19176bc8` | `f1854c6f30ac339032815fbee73a68af6fb931a5196fd7f316116d0a9df0834c` |
| `src/effects.c` | `31882ef07379d7d70a479cdb1ac9567dda9d1d05d8bbd89220e3a30c2ceb8ca3` | `1b60a43429ca0274d56b8e8b30ed377296fa1f25da751781933e0100ff9f7201` |
| `src/rate.c` | `0d2d36cac03c0e94056145b08eef8fc5a27449f20cda0709f9c5acf352798768` | `602a850339e02731d80b3870c4b22953d5aeae31e2c851a0dce448c2e852b023` |

The first seven rows apply to the immutable guard, the `src/rate.c` row to `reference_cascade.py`.
A one-byte change to any of these files still fails its check.

## Owner check of the engineering head (2026-12-30)

On the owner host, P90 restored exactly and built with FLAC, Ogg Vorbis, libsndfile and WavPack.
`make check` and 26 further check targets returned 0, except `check-dsd`, whose only failure is
`optional-wavpack-2ch` (OI-IO-05). `check-phase08` returned 0 with these identities applied as an
uncommitted trial. Repeatable (`-R`) output equalled P87 on nine routes, including Ogg Vorbis.
The owner memory-admission sweep (nine jobs, every limit from 8 to 128 MiB, absent and existing
output) ran 2,178 trials with no failure and no out-of-memory kill.
