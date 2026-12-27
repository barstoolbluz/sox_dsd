# Legacy per-job capacity model (W10)

The source projection is P51's exact dry sizing extraction, with the
historical legacy clock flag, not the strict64 exact clock. No DSP/math
change. The Python model retains arbitrary integer precision until an
explicit physical/ABI limit is considered. It evaluates the actual source
and working/native role and DFT minimum of one job, not a sampled maximum
used as a universal proof.

## FIFO capacity

Use the P51 per-stage recurrence for post-pass residual R and next-pass
reservation Q, including 128-frame input batches, initial preload, actual
DFT dimension, L/M, K=D-taps+1, polyphase and half FIR stage arguments.
Before EOF the paced path drains to the nominal rounded accepted count
before feeding again. Its cumulative surplus from the legacy clock is
bounded by ceil(max(0,N*(actual_gain - nominal_gain))), plus initial
bias and reservation. The actual gain is the product of unreduced
descriptor ratios. For a deferred last DFT, convert that holdback back
to its input frames with upward rounding; its output is one block only.
For the downstream source-derived native holdback allow another
ceil(2*native/working)+2 output frames (ceil working limit and native
rounding). Negative drift does not accumulate output storage; the
current finish still has a finite padding limit, and this model does not
prove successful finish for extremely long known input with negative drift.

FIFO reserve grows in powers of two from 16384 bytes; compaction occurs
when begin exceeds 16384. Use next power of two at least 8*high_water+
16384, or one DFT block at the empty deferred-final FIFO. Count the
capacity of all lane FIFOs plus one old allocation at a time in each
concurrently executing lane (not just one for the whole job). The
immutable coefficient bank is shared across lanes. In legacy AUTO replay
two banks per role can coexist while the old scan contexts retire; count
both. Include ctx/stage metadata, raw coefficient initialization and
FFT cache growth allowance 20*max_D. As in P51/P52, assumes private
profile settings, serialized initialization, LP64, fresh or bounded
FFT cache and no checkpoint path. The observations cover actual maximum
allocation at checked-reserve return and conservative old/new overlap;
they do not measure allocator internals.

## Extents and admission

For known input supply a *real upper bound* on frames reaching the
effect (not an untrusted container declaration); there is no 24h cap.
For unknown nonstandard input use the approved P56 maximum (source
rate *86400). For unknown standard families, the actual clock must
have exact composed gain, and disk extent is unknown. Legacy AUTO
spool is 4 bytes per admitted PCM sample per lane, with independent
signed extent per spool. DSF audio payload is 4096 bytes per channel
per ceil(native frames/32768) block; report separately from spool and
metadata. P56 does not cap the size of the spool in bytes independent
of source rate. Native frame rounding and aggregate count limits are
checked in the model; this does not replace CLI validation or account
for extra metadata and other output formats.

The optional external-bounds JSON is an arithmetic interface, not an
owner-approved runtime admission policy. Supply independently proven
non_SRC_heap, allocator_overhead, thread_stack_TLS, cgroup_file_cache,
other_cgroup_charge, output_metadata_disk, disk_available (bytes);
simultaneous_threads and physical_cores (counts). All are mandatory;
unknowns return INCOMPLETE. WITHIN_DECLARED_BOUNDS means only that the
sum of supplied bounds fits 32 GiB, 48 tasks and 16 cores and the declared
disk/free-space and arithmetic constraints. Fictional controls are
explicitly labeled; no zero defaults for missing values. No production
admission change is made. For standard-family unknown input, cannot
derive finite spool/output disk extent from the duration decision.

A runtime policy that cleanly refuses based on bytes and available
resources (rather than duration for known or standard-family input)
requires owner agreement. A cgroup hard memory limit alone is not proof
of clean refusal or a bound on the charged file cache. For an unlimited
stream, disk consumption cannot be bounded without a byte quota,
backpressure/spill strategy or external policy. Retain original output
and numerical policy. No release claim.
