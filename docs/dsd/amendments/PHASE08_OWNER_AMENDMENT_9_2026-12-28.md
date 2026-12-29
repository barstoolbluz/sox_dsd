# Owner AM3 activation record (2026-12-28)

1. AM3 (owner decision 2026-12-28). I approve exactly the 27 transitions of the AM3 ledger
   (p40f/evidence/AM3-FINAL-DELTA.json, p40f/tools/am3). The spec_scheduler.h frozen row is
   accepted by reference to 4bba00fa (W6A worker FP admission, merged through c70460a9); do not
   edit the ledger files, since verify-delta.py pins them. The donor parity prerequisite is met:
   owner checks 4a, 4b and 4c passed with GCC 14.4 and Clang 19.1.7 on tree 4327ddee (addendum
   `am3/RESULTS.md`).
   My check: tests/pcm64/qualification/immutable_reference_guard.py on d5e82fe fails with
   "UNAUTHORIZED AM3 SOURCE CHANGE: configure.ac". The ledger ends at the three Dec-23 commits
   (0a24539, c308a24, 09acd32). Later commits changed 12 of its 13 source paths, and the AM3
   pins chain through the AM4 to AM7 source tables, so a plain table swap cannot work.
   a. In one commit, make the guard accept the 27 approved transitions. Write the owner record
      yourself as a new amendment document in docs/dsd/amendments/, dated 2026-12-28, quoting
      item 1 of this prompt word for word, and pin it by hash as the guard pins the other
      amendments. For configure.ac, src/Makefile.am and src/sox_ng.c the p11, act and static
      values of am3-proposed.json are not all equal; accept each approved value in the lineage
      that verify-delta.py checks (0a24539, then c308a24, then 09acd32). Keep
      every earlier approved value and the original pinned trees. The guard must still fail
      closed on any change outside the 27.
   b. Approve nothing beyond the 27. For each source or frozen path that still fails on the new
      head, write a proposed ledger from the AM3 endpoints to the head (path, before, after,
      commits, scope) in the form of am3-proposed.json, with a read-only verify script and
      negative controls. The verify script must list every remaining failure, because the guard
      stops at the first. That ledger is owner-only; do not add its values to the guard.
   c. Build the new head and run verify-delta.py unchanged, the guard, the 1b verify script and
      tests/dsd/test_legacy_sdm_guard_policy.py on it. These runs are required. Report each
      result, and the guard's first failure if it still fails. A guard that fails on later,
      unapproved deltas is the expected result, not a defect to fix in source.

The engineering record activates only the exact endpoints in the two independently pinned AM3 ledgers. No later change is approved.
