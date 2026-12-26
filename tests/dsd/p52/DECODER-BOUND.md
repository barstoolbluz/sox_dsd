# Unpaced decoder storage bound

This extends the existing P49 front/adapter and P51 stage inequalities; it
does not repeat either census. The domain is the cross product of five
intermediate clocks, ten PCM clocks, nine DFT minima, and at most 64 lanes.
The Cartesian domain deliberately includes strict-bandwidth rejects.
Identity has no stage/FIFO allocation. On the other 405 configurations,
the dry planner uses the decoder's actual clock flag (zero), not the
encoder's exact-clock override. The product of stage gains equals out/in
in every configuration; therefore the legacy clock's rounding cannot
accumulate a sustained output surplus.

For each non-final FIFO use P51's post-pass residual R and reserve Q
recurrence, with 128 input frames (one in normal decoder calls, at most
128 zeroes per finish batch). For an interval of k input frames starting
at any completed pass, the total output gain is at most g*k+A: propagate
the possible initial R at each stage and its phase allowance e, rounding
up at every stage. A starts at zero. A separate initial bias I uses the
actual initial preloads instead of R. Thus cumulative generated count is
at most g*accepted+I. Neither inequality depends on signal values.

The final FIFO needs a separate argument: the unpaced process call can
feed its one intermediate input even after its output capacity fills.
The reconstruction can deliver at most P+ceil(N/D) before finish and
2P+ceil(N/D) during finish; here D=native/intermediate, P is the edge
extension in intermediate frames, and N is accepted native frames.
The native target is round(N*out/native); the SRC's delivery is capped
by round(accepted*g). P is a multiple of the reduced input denominator,
so the exact leading trim is P*g.

During process, if the adapter queue is nonempty immediately before an
intermediate push, the adapter has already delivered its native target
(otherwise it pops first). The SRC has delivered at least that much.
By the two cumulative count bounds, final FIFO occupancy at that anchor
is at most ceil((2P+2)*g)+I+2 (using both edges even before finish).
The queue itself cannot be full at a process push: the excess of its
SRC delivery after trim over the target is at most ceil(g)+2, less than
64 in all plans. During finish, intermediate pushes occur with empty
queues, since phase clocks and delivery counts are channel invariant.

At an empty adapter queue, a push has capacity 64. If fewer than 64
outputs are transferred, the final FIFO was empty or the rounded
accepted clock limit was reached before feeding that last input; the
remaining surplus is at most I+ceil(g)+single-pass reserve+2.
Otherwise each consecutive full-capacity push drains 64, and produces
at most g per push plus the single interval allowance A over the entire
run. Since g<64, length of such a run cannot increase the bound beyond
A plus the anchor. This includes the last input fed after the cap
filled. Finish-only zero padding occurs only if available returned zero
while the final count still has room, hence the final FIFO is empty
then. Its next reservation is bounded by Q as before. Taking a loose
sum of all terms yields H_final=ceil((2P+2)*g)+I+A+Q+2.

Requested FIFO allocation is bounded by the next power of two at least
8*H+16384 (compaction threshold). Unlike the paced encoder, the decoder
has independent coefficient banks for every lane. Include every bank,
one raw coefficient startup allocation, one old/new FIFO realloc
overlap, and the P51 cache allowance (20 times maximum admitted DFT
length). Cache qualification is for a fresh job or previously bounded
cache. The result is a conditional source-derived storage envelope on
LP64; it is not allocation instrumentation or an RSS/cgroup guarantee.
The bound composes with the existing P49 front/adapter peak without
crediting non-overlap. It excludes allocator metadata/fragmentation,
other codec/effect buffers, worker stacks, spool and writer/file-cache,
and unrelated previously enlarged FFT caches.
