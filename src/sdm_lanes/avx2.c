/* Compiled with AVX2, without FMA. */
#define LANES_NAME(n) lsx_sdm_lanes_avx2_##n
#include "kernels.inc"
