/* R5 stationary-direct encoder interface; the state layout mirrors the
 * frozen fixed-gain.c ABI. No queue, speculative state or recovery. */
#ifndef LSX_DSD_SDM256_H
#define LSX_DSD_SDM256_H
#include <stddef.h>
#include <stdint.h>
#include "dsd_sdm_lanes.h"
#define LSX_SDM256_CANDIDATE_ID "fe64aaaaeab60a3305f3beae325d8a5edf5fa44c929569d2811775e50e4ffd8f"
typedef struct { double q[19]; uint64_t samples; uint32_t history; } lsx_r5_state;
typedef struct { uint64_t samples,ones; uint32_t minpop,maxpop; double peak[8],peak_q,peak_balance; uint64_t plans,words_tested; } lsx_r5_stats;
typedef struct {
 double coef[4][4]; unsigned h,commit,period,short_group,long_group;
 const double *center,*v,*d,*bias,*short_phi,*long_phi;
} lsx_r5_plan;
typedef int (*lsx_r5_run)(const lsx_r5_plan *,const double *,lsx_r5_state *,const double *,double,int8_t *,size_t,lsx_r5_stats *);
typedef struct { lsx_r5_state state; lsx_r5_run run; const char *backend;
  lsx_sdm_lanes_fn lanes; } lsx_sdm256;
int lsx_sdm256_init(lsx_sdm256 *);
int lsx_sdm256_process(lsx_sdm256 *,const double *,int8_t *,size_t,lsx_r5_stats *);
/* One stream (r NULL) or two, by the two-channel kernel: up to
 * LSX_SDM_LANES_BLOCK samples of magnitude 0.5 or less. w: see
 * dsd_sdm_lanes.h. Returns 0 with nothing changed if lsx_sdm256_process must
 * do this block. */
int lsx_sdm256_block(lsx_sdm256 *l,lsx_sdm256 *r,const double *x,const double *y,size_t n,uint64_t *w);
static inline const char *lsx_sdm256_status_reason(int status)
{
  switch(status) {
    case 1:return "invalid argument or input domain";
    case 2:return "quantizer, balance or state bound";
    case 3:return "population bound";
    case 4:return "floating-point environment";
    default:return "unknown failure";
  }
}
#endif
