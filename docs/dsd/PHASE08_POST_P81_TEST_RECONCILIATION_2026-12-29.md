# Post-P81 Phase 08 test reconciliation (development, production HOLD)

Owner continuation authorizes finishing the existing Phase 08 engineering; no
change to the sealed reference, production source, guard, or owner gates.

P2: W2 commit 4eb9ce3389cfb0ba5b515e6392167a754ecb1cc8 changed FFT4G
twiddle generation. Replaying the sealed taps with its parent FFT produced the
entire old packed-bin arrays; replay with the current FFT produced the entire
current arrays. The 2x snapshot is byte-identical; the 4x differs only at packed
bin indices 975, 5070, 7219. Exact old/new binary64 words are enumerated in the
test, with exact hashes of FFT4G and its deterministic trig dependencies.
The expected bytes are derived in memory from the unchanged sealed snapshot.
No coefficient, phase, clock, tolerance, or other snapshot change is admitted.
Each of these three transitions must occur; unrelated tap, clock and bin
mutations fail. The independent prepared-filter check remains in force.

P3: the original numeric-zero boundary oracle remains applicable to all 32
cases, every original sampled output row, 192/256/384-bit computations and
the two wrong-tail controls. The paired decoder now publishes the continued
lane. A test-only read-only ELF interposer observes actual SRC input and output
pairs; an uninstrumented CLI run must return exactly the same output words.
The reference input must agree with the independent five-FIR reconstruction,
including the offered tail and exact zero prefix/suffix. Its trimmed reference
output must pass the original numeric-zero oracle and screen. The actual
continued output is checked independently with the same high-precision final
SRC coefficient operator, from the captured continued upstream inputs and the
exact prefix/trim clock. At sampled rows outside literal differing input support,
both output words must match exactly. This is not an independent predictor
qualification; owner edge continuation tests retain that scope.

D11 and the final ledger must consume the owner-expanded 88 native decoder
cases, validate the exact interior frame counts (empty interior alone allows
null error), and require every rate/profile/backend/pattern interior witness.
The original 32 P3 cases, sampled rows, original screens, and negative controls
remain required; continued-lane screens and additional P2 mutation checks are
required as well. Universal FFT4G/libm, compile/ISA premises, D16 reference
approval and release authorization remain open. No gate has been promoted.
