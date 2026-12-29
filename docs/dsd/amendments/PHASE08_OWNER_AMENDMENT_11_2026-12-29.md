# Phase 08 owner amendment 11 (2026-12-29)

## Owner direction, item 2 (verbatim)

2. Phase 08 front-end re-pin (DECISIONS E2), in one commit after item 1.
   tests/pcm64/qualification/reference_cascade.py (verify_frozen_encoder_frontend) compares
   src/rate.c and src/rate_internal.h with the sealed manifest reference/accepted-8005f35.json; both
   matched at af69e13 and changed through the 26 commits of decisions/frontend-pin-ledger.tsv.
   a. Accept the 71438f6 values of src/rate.c (sha256 0d2d36ca...) and src/rate_internal.h
      (7bde31fd...) for exactly those 26 commits. Read the full hashes from the files.
   b. Do not edit accepted-8005f35.json and do not add, remove or change any file under
      tests/pcm64/qualification/reference/ (the guard pins that tree). Keep the comparison for
      the other five frozen files and the existing pcmdsd.c/pcmdsd.h route unchanged.
   c. Negative control: a one-byte change to either file must still fail reference_cascade.py.
   d. Write docs/dsd/amendments/PHASE08_OWNER_AMENDMENT_11_2026-12-29.md: quote item 2 word for
      word and the E2 decision from DECISIONS.md, and list the 26 ledger rows. Pin it by hash as
      amendment 10 is pinned. The only guard change allowed: AMENDMENT11 path and SHA-256
      constants, their check in owner_approvals() and one approvals entry, as for amendment 10.
      Do not add rate.c or rate_internal.h to the guard.
   e. Run check-phase08 on a shared build. Its D9/D10 boundary hook loads into the shared library
      with LD_PRELOAD, so a static build cannot run it. Report every stage. If a later stage fails,
      stop and report its message; do not change it.

## E2. Phase 08 certified encoder front-end pin: re-pin by owner amendment
Owner answer: "Re-pin with amendment (Recommended)" — "Approve the new rate.c/rate_internal.h at the release head by
an owner amendment that lists the approved commits; the model writes it with a negative control, like the AM3/ledger
approvals."

- tests/pcm64/qualification/reference_cascade.py (verify_frozen_encoder_frontend) compares src/rate.c and
  src/rate_internal.h with the sealed predecessor manifest tests/pcm64/qualification/reference/accepted-8005f35.json.
  Both matched at af69e13 and differ at 6f81b4b:
  - src/rate.c: manifest e18f7703bc07..., head 0d2d36cac03c... (26 commits)
  - src/rate_internal.h: manifest cf225186b75a..., head 7bde31fd0df9... (9 commits, a subset)
- decisions/frontend-pin-ledger.tsv: the 26 commits af69e13..6f81b4b that change either file (full hashes, subjects,
  1/0 per file). This is the approved scope.
- The immutable guard pins tests/pcm64/qualification/reference/ (file bytes and membership), including
  accepted-8005f35.json. It does not pin reference_cascade.py.
- The other FRONTEND_FROZEN_FILES (pcmdsd_coeffs.h, pcmdsd_guards.h, dsd_kernels_scalar.c) still match; the
  pcmdsd.c/pcmdsd.h route is unchanged and passes.
- Owner host, check-phase08 on a shared out-of-tree build of 71438f6: guard PASS, D6 5/5 + 10/10 mutation controls PASS,
  unified decoder witness 88 cases PASS, D9/D10 8 cases PASS, then FAIL "certified encoder front end changed: src/rate.c"
  (evidence/checks-confirm/check-phase08-summary.txt). No later stage of check-phase08 has run on the owner host.

## Approved terminal file identities at 71438f696ba91374f9b4cff1ce774eacc95af95c

- `src/rate.c`: `0d2d36cac03c0e94056145b08eef8fc5a27449f20cda0709f9c5acf352798768`
- `src/rate_internal.h`: `7bde31fd0df97774eb055e8b2539b06e4cc31b2d90e3d4a033a7eda73a53eb2f`

## Approved 26-row ledger (verbatim TSV)

```tsv
commit	subject	src/rate.c	src/rate_internal.h
baf0cc1f6979dc264caa9d00e0bcc9c8fdc6028a	Admit nonzero phase remainder in paired frequency-domain SRC	1	0
5131db1635c1fb6390a806ebed107f9f5626e106	Run the paired rate effect on single words in the interior	1	0
27b243c515cd404cd2edad2b100f6574faf8b367	Zero-spill rate effect (R15-C reference) and DSD reference lane	1	0
25f821436124f186fdaac7fa084b3a71d55110f2	Pair the decoder-side SRC with a numeric-zero reference reconstruction	1	1
926901c3df30ed74afb19898eedcab5fcbb45c07	Pair every finite SRC stage type by literal-support selection	1	0
408a4385a0012456a64979f9d79a07426f26c9c2	Keep reference arithmetic and local edge deltas in paired finite SRC	1	1
4da7ec470629ddcb75e8eb151ad034da9ba9d7fe	Keep the historical private SRC FFT grid across decode edge continuation	1	1
4eb9ce3389cfb0ba5b515e6392167a754ecb1cc8	Port W2 deterministic legacy trigonometry from cac834b0	1	0
45d45f979076dbdc16a4ce4636fc5e72c1ba2dbf	Charge checked DSD heap and memory-backed file growth before allocation	1	0
2e3b57edaae97e56a4caf40521a0fa036fe40645	Derive legacy finish allowance from the finite target and exact stage ratios	1	1
87243bdcc0247abcdddef9bb7248f6fd0f8c9cc2	Pace ordinary legacy effect SRCs without changing their phase arithmetic	1	1
e56ab609ee31783123b31ac55f2e2480165f7903	Bound front-end edge storage and qualify transactional allocation refusals	1	0
751dcbea18283b6f57d793cdabe5e31a656cc418	Bound public rate drain to the final legitimate frame count	1	0
570be80b070198365bbad6bae5521ee1dfef724d	Owner patch 04-rate-windowed-lpc-extension	1	0
2309ff55dcb2ac50a7d8a3d9fbba9b756bc7dee2	Owner patch 02-rate-lpc-history-and-drain	1	0
221b1c2e33ea49b8213504d188ecaf33057398c0	P40G: propagate FLAC finalization failure, check SRC extents, remove FFT index libm, refuse overlapping W7 lanes	1	0
23624ecb9691ba3ed033d2cdc4933eafa9ce2c96	Share pristine finite SRC coefficients per job and return runtime FIFO failures	1	1
ab35a1b0b61ce497752fa60baac007f91baf787b	Return finite SRC startup allocation failures without terminating process	1	0
4f5a75c341a6aa02140c5b38effce062e335af29	Bound extreme paced SRC final DFT bursts; isolate W6A settlement for testing	1	0
48ebd94384508e4ec40938b866fd8f0d03fc9688	R7 P37: exact rational clock for paced encoder SRC and bounded support	1	0
6f27d24cccae87baafc5ba0e4c95379cc50b698a	R7 isolated W10: opt in to paced strict64 encoder SRC	1	1
0a750cb07baa038dbb839a0fce3bfa91f824a404	R7 isolated W10: decouple finite SRC delivery from legacy signed counter	1	0
7172580ebf232332dea46176bd26b31b18d54d3a	R7 P3: ordered independent complex spectral multiply in finite AVX2 route	1	0
693eaa5ea83a143de7604bd657ab105b0437bb67	R7: isolate ordered SIMD butterfly lanes in private finite SRC (AVX2)	1	0
8d2c1fdbfcc024e28d17aacbc6c8bc80812f4624	W6A reuse bounded FIFO reservation and test symbol isolation from W5	1	1
0b5a2d79e6fbac5523cfd0e3f5ff057f4f8730e6	W5.1 reuse ordered live-FIFO checkpoint primitives and isolate test symbols	1	1
```
