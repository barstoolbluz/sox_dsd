/* Private DSD1024 SDM-8 native interface. No installed ABI. */
#ifndef LSX_DSD_SDM1024_H
#define LSX_DSD_SDM1024_H
#include <stdint.h>
#include <stddef.h>
#include "dsd_sdm_lanes.h"
#define LSX_SDM1024_ID "a2d3a44c9d11d956"
#define LSX_SDM1024_HZ 45158400u
#define LSX_SDM1024_BATCH 512u
typedef struct { double a[8],g[8],bias; uint32_t order; } lsx_sdm1024_config;
typedef struct {
  double s[8],peak[8],vpeak,prev;
  uint64_t frames,ones,excursions,maxrun,run;
  uint32_t hist,histn,pop,minpop,maxpop,status,coord;
} lsx_sdm1024_state;
typedef size_t (*lsx_sdm1024_mono)(const lsx_sdm1024_config *,lsx_sdm1024_state *,const double *,size_t,size_t,uint8_t *);
typedef size_t (*lsx_sdm1024_pair)(const lsx_sdm1024_config *,lsx_sdm1024_state *,const double *,size_t,uint8_t *,size_t);
typedef struct {
  lsx_sdm1024_state state;
  const lsx_sdm1024_config *config;
  lsx_sdm1024_mono mono;
  lsx_sdm1024_pair pair;
  const char *backend, *pair_backend;
  lsx_sdm_lanes_fn lanes;
  lsx_sdm_mono_fn alone;
} lsx_sdm1024;
/* Frozen tree-sum controller. Unknown forced ISA tier fails closed. */
int lsx_sdm1024_init(lsx_sdm1024 *);
size_t lsx_sdm1024_process(lsx_sdm1024 *,const double *,size_t,uint8_t *);
/* Common-prefix stereo. x is interleaved; packed output is planar. */
size_t lsx_sdm1024_process_pair(lsx_sdm1024 *,lsx_sdm1024 *,const double *,size_t,uint8_t *,size_t);
/* One stream (r NULL) or two, by the two-channel look-ahead kernel: up to
 * LSX_SDM_LANES_BLOCK samples of magnitude 0.5 or less. w: see
 * dsd_sdm_lanes.h. Returns 0 with nothing changed if the functions above
 * must do this block. */
int lsx_sdm1024_block(lsx_sdm1024 *l,lsx_sdm1024 *r,const double *x,const double *y,size_t n,uint64_t *w);
/* Diagnostic mapping used by the CLI; keep private across shared-library linkage. */
static inline const char *lsx_sdm1024_status_reason(unsigned s)
{
  switch(s) {case 0:return "ok";case 1:return "input admission";case 2:return "quantizer input bound";
    case 3:return "physical coordinate bound";case 4:return "population bound";
    case 6:return "floating-point environment or stream invariant";default:return "unknown failure";}
}
#endif
