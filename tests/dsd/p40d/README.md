Private finite-SRC startup allocation refusal probes. These are link-local
GNU ld --wrap test programs, not installed or part of the default build.
Build with the configured header, static library and its actual dependencies.
alloc-init.c + heap-fault.c wrap malloc/calloc/realloc/free/strdup; set
FAIL_AT to each allocation ordinal in a successful cold process, invoking
the same source/profile/channel arguments in a new process each time.
cache-fault.c wraps realloc only. It tests cold and warm failed growth of
each of the three FFT-cache arrays followed by exact retry; use a bounded
test timeout to detect a retained writer lock. Cache bytes that survive
partial growth remain valid until normal cache destruction.
No allocator wrapper changes production behavior. Run the predecessor
successful-output, planner, and decoder regressions after linking the patch.
These probes do not exercise runtime FIFO refusal or dynamic-library
internals, and do not establish concurrent cache-shutdown safety.
