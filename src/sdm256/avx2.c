/* Compiled independently with AVX2 and POPCNT enabled. */
#define direct_run lsx_r5_avx2_direct
#define block_run lsx_r5_avx2_block
#include "fixed-gain.c"
