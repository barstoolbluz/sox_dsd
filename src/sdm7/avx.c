/* Namespace the imported ABI. AVX1 certified non-fused rank screen; strict exact state advancement. */
#define sdm7_fp_ok lsx_avx_fp_ok
#define sdm7_run lsx_avx_run
#define sdm7_run_predict lsx_avx_run_predict
#define sdm7_encode lsx_avx_encode
#define sdm7_encode_predict lsx_avx_encode_predict
#define sdm7_run_block lsx_avx_run_block
#define sdm7_run_viability lsx_avx_run_viability
#define sdm7_run_overlap lsx_avx_run_overlap
#define sdm7_r9_spec_create lsx_avx_r9_spec_create
#define sdm7_r9_spec_destroy lsx_avx_r9_spec_destroy
#define sdm7_r9_spec_stats lsx_avx_r9_spec_stats
#define sdm7_r9_spec_run lsx_avx_r9_spec_run
#define SDM7_VIABILITY_FAST 1
#define SDM7_OVERLAP_SIMD 1
#include "common/sdm7.c"
