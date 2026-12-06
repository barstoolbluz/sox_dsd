/* Namespace the imported ABI. New four-lane planner; the included controller source is unmodified. */
#define sdm7_fp_ok lsx_avx2_fast_fp_ok
#define sdm7_run lsx_avx2_fast_run
#define sdm7_run_predict lsx_avx2_fast_run_predict
#define sdm7_encode lsx_avx2_fast_encode
#define sdm7_encode_predict lsx_avx2_fast_encode_predict
#define sdm7_run_block lsx_avx2_fast_run_block
#define sdm7_run_viability lsx_avx2_fast_run_viability
#define sdm7_run_overlap lsx_avx2_fast_run_overlap
#define sdm7_r9_spec_create lsx_avx2_fast_r9_spec_create
#define sdm7_r9_spec_destroy lsx_avx2_fast_r9_spec_destroy
#define sdm7_r9_spec_stats lsx_avx2_fast_r9_spec_stats
#define sdm7_r9_spec_run lsx_avx2_fast_r9_spec_run
#define SDM7_VIABILITY_FAST 1
#define SDM7_OVERLAP_SIMD 1
#include "common/sdm7.c"
#ifdef SDM7_AVX2_WORKERS
#include "avx2_fast/workers.inc"
#endif
