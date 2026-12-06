#define FUSE_BIAS
#define encode_batch lsx_sdm1024_tree_fma_pair
#define fp_ok lsx_sdm1024_tree_fma_pair_fp_ok
#define lane_count lsx_sdm1024_tree_fma_lanes
#include "stereo_byte.inc"
