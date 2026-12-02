#ifndef SDM7_BLOCK_H
#define SDM7_BLOCK_H
#include "sdm7.h"
#define SDM7_BMAX 32
#define SDM7_WMAX 32
/* Experimental actual-input lookahead; commit==horizon (no retained plan).
 * Triangular factor of finite-horizon quadratic objective, beam width fixed. */
typedef struct {int horizon,width;double R[SDM7_BMAX][SDM7_BMAX], state[SDM7_BMAX][7],input[SDM7_BMAX][SDM7_BMAX];double dc[7],dc_cap;} sdm7_block;
int sdm7_run_block(const sdm7_coeff *,const sdm7_block *,sdm7_state *,const double *,double,int8_t *,size_t,sdm7_stats *);
#endif
