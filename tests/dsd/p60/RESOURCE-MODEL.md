# Conditional whole-job resource model, schema p60

P58's legacy SRC bound is unchanged. Supply an external JSON whose
schema is "p60" to its --external-bounds option. The original schema
remains accepted. All values are independently established nonnegative
integer byte bounds, not observed peaks or guessed allowances.

* memory_available: available job memory after other jobs, additionally capped at 32 GiB.
* non_SRC_heap: effects, controller and all other requested heap, excluding SRC, codecs and writer.
* codec_heap, writer_heap, allocator_overhead: separate requested allocations and allocator metadata/fragmentation.
* threads: list of simultaneous groups, each with count, stack, guard and tls bytes per thread.
  Include the main, runtime, codec, controller and effect threads in the appropriate groups.
  Reserve guard address space conservatively as if charged; do not double count TLS in stack.
* physical_cores: independently established simultaneous physical core count.
* regular_file_cache: upper bound on all charged non-tmpfs cached and dirty pages and filesystem metadata.
* other_cgroup_charge: remaining charged memory, including kernel and shared state not already counted.
* output_metadata_disk: DSF header and all additional output bytes outside the modeled audio extent.
* spool_fs, output_fs: identifiers of actual filesystem allocation domains; same filesystem means same identifier.
  spool_fs can be omitted for a job with no spool.
* filesystems: mapping from identifier to block_bytes, available_bytes, other_disk_bytes and memory_backed (boolean).
  other_disk_bytes includes independent filesystem overhead bounds. For memory-backed filesystems
  use an upper bound rounded also to the charge granularity (page size), and include metadata;
  the allocation total is added to the memory charge, not included again in regular_file_cache.

Missing fields and unknown unbounded extents yield INCOMPLETE. A false count check or an
over-budget arithmetic result yields OVER_OR_INVALID. WITHIN_DECLARED_BOUNDS has no runtime
authority: it is conditional on separately proven inputs. In particular the legacy SRC
negative-drift finish proof remains open. This schema does not set quotas or reserve memory,
and cannot describe arbitrary unknown-length standard-family streams as bounded by duration.
