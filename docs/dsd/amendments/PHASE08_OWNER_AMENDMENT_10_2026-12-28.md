# Owner ledger approval record (2026-12-28)

5. Ledger approval (DECISIONS D1), last, in one commit: make the guard accept the head values of
   the 17 paths for exactly the 58 commits of decisions/ledger-58-commits.tsv plus your item 2 and
   3 commits (only the guarded paths those commits change). Activate AM8_NEW so the R15 DSD512
   controller files are pinned, with a negative control that a changed R15 file fails the guard.
   Write a new amendment document quoting item 5 word for word and pin it by hash; move the AM3
   activation record (PHASE08_OWNER_AMENDMENT_8_2026-12-28.md; the R15 draft is also numbered 8)
   to the next free amendment number and re-pin it. Then run the full guard on the new head
   (expect PASS), verify-delta.py unchanged, verify-remaining.py (expect no remaining path) and
   tests/dsd/test_legacy_sdm_guard_policy.py. Report each result.

Engineering record: exact owner-supplied ledger identities and scoped fixes.

- ledger-58-commits.tsv: 823ac60683c4c53d52c905a2a57a53de3d3aa00dedd218ef4af078c9352473ea
- ledger-recomputed-with-blobs.json: c9d6b6d9c81c66a77cc663d9d5ea1f733caad7faf2504e83445a66fb8c0f2d39
- D2: 879d27f9bd57459ddc35b9526a39bdb62a8693e2 (src/libsox_i.c, outside the guarded paths).
- D3: ad4a02638464d06893048fd620b39ea2c0a1d3c3 (src/sox_ng.c, only its new terminal digest).
- AM8_NEW: activate the existing 20 exact R15 file identities.
- AM3 activation record moved unchanged to amendment 9, SHA-256 cc723fb4889353020c6d98ed4b5a38d2aca64c1c4e276aec6d45bc99cf954b1c.
