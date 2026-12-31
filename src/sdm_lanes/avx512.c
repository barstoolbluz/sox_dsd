/* 256-bit vectors with the AVX-512VL/DQ forms and 32 registers; no FMA. */
#define LANES_AVX512
#define LANES_NAME(n) lsx_sdm_lanes_avx512_##n
#include "kernels.inc"
#include "mono.inc"
