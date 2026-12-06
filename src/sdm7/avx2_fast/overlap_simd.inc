/* Instantiate the certified four-lane planner with AVX2/FMA rank arithmetic
 * and the existing cancellable speculative prefix hook. The AVX1 build uses
 * exactly the same source with non-fused ranks and without worker hooks. */
#define SDM7_AVX2_PLANNER 1
#define plan_avx plan_fast
#include "../avx/overlap_simd.inc"
#undef plan_avx
#undef SDM7_AVX2_PLANNER
