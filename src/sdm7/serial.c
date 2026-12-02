/* Namespace the imported ABI. The included controller source is unmodified. */
#define sdm7_fp_ok lsx_serial_fp_ok
#define sdm7_run lsx_serial_run
#define sdm7_run_predict lsx_serial_run_predict
#define sdm7_encode lsx_serial_encode
#define sdm7_encode_predict lsx_serial_encode_predict
#define sdm7_run_block lsx_serial_run_block
#define sdm7_run_viability lsx_serial_run_viability
#define sdm7_run_overlap lsx_serial_run_overlap
#define sdm7_r9_spec_create lsx_serial_r9_spec_create
#define sdm7_r9_spec_destroy lsx_serial_r9_spec_destroy
#define sdm7_r9_spec_stats lsx_serial_r9_spec_stats
#define sdm7_r9_spec_run lsx_serial_r9_spec_run
#define SDM7_VIABILITY_FAST 1
#define SDM7_OVERLAP_SIMD 1
#define R10_BLOCK_PERCENT 40
#include "common/adaptive-driver.c"
