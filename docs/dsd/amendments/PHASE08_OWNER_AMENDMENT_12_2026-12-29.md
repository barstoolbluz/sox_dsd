# Phase 08 owner amendment 12 (2026-12-29): SoX DSD 2.0.0 release identity

## Owner decisions (verbatim)

- Release candidate (W11): "Select P82 023c1303 (Recommended)", that is
  023c1303961cd7b996e09efa7e6dc7e44d71acb0 (tree 165de5d8939b7b1ddbf371e9177e8392b0638b6d),
  exported with its history re-authored as edae79c54b2b.
- "let's get 2.0.0 out."
- "waive pinned W7 for 2.0.0 and start the release export"
- Release commit: "Bump + drop suffix (Recommended)": set the version to 2.0.0 and print only the
  SoX DSD release in the `sox --version` banner, as decided for 1.1.6.
- Guard: "Do it here (Recommended)": an owner amendment approves the new identities of exactly the two
  guard-pinned files that the release commit changes.

## Scope

The immutable guard (`tests/pcm64/qualification/immutable_reference_guard.py`) pins `configure.ac` and
`src/sox_ng.c` by SHA-256 (P79_AM3_SOURCE, amendment 10). This amendment approves one further identity
for each file. It changes nothing under `tests/pcm64/qualification/reference/` and no other pinned file.

| File | Change | Predecessor SHA-256 (P79/AM10 final) | Approved SHA-256 |
|---|---|---|---|
| `configure.ac` | `AC_INIT([sox_dsd], [1.1.0], ...)` becomes `[2.0.0]` | `a8d8ef7bee8dc912de1025998ba7d7b94658e58bc84228655b65805c659c72a9` | `3bf479f74fb9b04b3b7e70194cde6514256e60f87ca4964cc4f628fc607634cd` |
| `src/sox_ng.c` | `display_SoX_version()` prints `SoX DSD v<version>` without ` (based on sox_ng <base>)`; comment reworded | `b46544d31bc580f16ae4867d6813fee39ceb604e200990f054febc1a86b6c6eb` | `e870beeb63cadeae5247f61d4891744743b6e46aab1e1a90d2a615ba19176bc8` |

`SOX_DSD_UPSTREAM_BASE` stays defined in `configure.ac` (14.8.1). No DSP, routing, profile, gain or
output-byte change: the two edits change only the reported version and the banner text.

## Guard change allowed

Only: the AMENDMENT12 path and SHA-256 constants and their check in `owner_approvals()`, one approvals
entry, and one table `RELEASE_200_SOURCE` with the two rows above, applied after the P79/AM10 step
(predecessor must be an already-approved identity; the approved identity is added). A one-byte change
to either file must still fail the guard.
