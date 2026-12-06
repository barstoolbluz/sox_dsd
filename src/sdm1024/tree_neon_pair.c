#define LANES 2
#define SCALAR_TELEM
#define encode_batch lsx_sdm1024_tree_neon_pair
#define fp_ok lsx_sdm1024_tree_neon_pair_fp_ok
#define lane_count lsx_sdm1024_tree_neon_lanes
#include "batch_byte.inc"
