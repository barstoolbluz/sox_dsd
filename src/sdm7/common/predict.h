#ifndef SDM7_PREDICT_H
#define SDM7_PREDICT_H
#include "sdm7.h"
#define SDM7_HMAX 8
/* Constant-input receding horizon. No persistent predictor history. */
typedef struct { int horizon; double linear[SDM7_HMAX][8]; double cost[1<<SDM7_HMAX]; } sdm7_predict;
int sdm7_run_predict(const sdm7_coeff *,const sdm7_predict *,sdm7_state *,const double *,double,int8_t *,size_t,sdm7_stats *);
void sdm7_encode_predict(const sdm7_coeff *,const sdm7_predict *,sdm7_state *,const double *,double,int8_t *,size_t);
#endif
