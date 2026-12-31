/* Dispatch and immutable R5 coefficients. The source JSON is retained for
 * independent comparison; hexadecimal literals preserve every binary64 bit. */
#include "dsd_sdm256.h"
#include <stdlib.h>
#include <string.h>
#include <fenv.h>
#ifdef SDM256_X86
#include <xmmintrin.h>
#endif
extern int lsx_r5_portable_direct(const lsx_r5_plan *,const double *,lsx_r5_state *,const double *,double,int8_t *,size_t,lsx_r5_stats *);
#ifdef SDM256_X86
extern int lsx_r5_avx2_direct(const lsx_r5_plan *,const double *,lsx_r5_state *,const double *,double,int8_t *,size_t,lsx_r5_stats *);
#endif
static const lsx_r5_plan plan = { .coef = {
    {-0x1.ffe4f936dcff4p+0, 0x1.ffc9f26db9fe8p-1, -0x1.142990d401d68p+0, 0x1.2b8dc3a02fc1bp-2},
    {-0x1.ffedf827268d5p+0, 0x1.ffe4f9922ad2bp-1, -0x1.fa406237de2efp+0, 0x1.f8a4afa6a2e02p-1},
    {-0x1.ffe8babbd3981p+0, 0x1.ffe4f9922ad2bp-1, -0x1.f1c5a156e3608p+0, 0x1.ec2e54e3fb4e8p-1},
    {-0x1.ff9814abb5e18p+0, 0x1.ffe4f9922ad2bp-1, -0x1.c31a62bfcc50ep+0, 0x1.957bd94df6685p-1}
  } };
static const double gain[8] = {0x1.0000000000000p+0, 0x0.0p+0, 0x1.0000000000000p+0, 0x0.0p+0, 0x1.0000000000000p+0, 0x0.0p+0, 0x1.0000000000000p+0, 0x0.0p+0};
int lsx_sdm256_init(lsx_sdm256 *p)
{
  const char *force=getenv("SOX_DSD_SDM256_BACKEND");
  if (!p) return 1;
  memset(p,0,sizeof *p);
  if (force && strcmp(force,"auto") && strcmp(force,"portable") && strcmp(force,"avx2")) return 1;
#ifdef SDM256_X86
  if ((!force || strcmp(force,"portable")) &&
      __builtin_cpu_supports("avx2") && __builtin_cpu_supports("popcnt")) {
    const lsx_sdm_lanes *lanes=lsx_sdm_lanes_select();
    p->run=lsx_r5_avx2_direct;p->backend="sdm256-r5-avx2";
    /* A forced backend runs its reference kernel only. */
    if (lanes && (!force || !strcmp(force,"auto"))) p->lanes=lanes->dsd256;
  }
#endif
  if (!p->run) {
    if (force && !strcmp(force,"avx2")) return 1;
    p->run=lsx_r5_portable_direct;p->backend="sdm256-r5-portable";
  }
  return 0;
}
int lsx_sdm256_process(lsx_sdm256 *p,const double *in,int8_t *out,size_t n,lsx_r5_stats *stats)
{
  if (!p || !p->run || (!in && n)) return 1;
  return p->run(&plan,gain,&p->state,in,0.,out,n,stats);
}
/* The state and population bounds of the reference hold at every block
 * boundary; the first 27 decisions have no population bound and stay there. */
static int ready(const lsx_sdm256 *p,size_t n)
{return p->lanes && p->state.samples>=27 && n<=UINT64_MAX-p->state.samples && !(p->state.history&~0x0fffffffu);}
int lsx_sdm256_block(lsx_sdm256 *l,lsx_sdm256 *r,const double *x,const double *y,size_t n,uint64_t *w)
{
#ifdef SDM256_X86
  lsx_sdm256 *p[2]={l,r?r:l};
  double z[18];
  unsigned c,j,least,most;
  if (n>LSX_SDM_LANES_BLOCK || !ready(l,n) || !ready(p[1],n) || p[1]->lanes!=l->lanes ||
      fegetround()!=FE_TONEAREST || (_mm_getcsr()&((1u<<15)|(1u<<6)))) return 0;
  for (c=0;c<2;++c) for (j=0;j<9;++j) z[2*j+c]=p[c]->state.q[j];
  if (!l->lanes(z,NULL,x,r?y:x,n,w)) return 0;
  for (c=0;c<(r?2u:1u);++c) {
    lsx_sdm_lanes_population(p[c]->state.history,w+c,n,&least,&most);
    if (least<4 || most>24) return 0;
  }
  for (c=0;c<(r?2u:1u);++c) {
    for (j=0;j<9;++j) p[c]->state.q[j]=z[2*j+c];
    p[c]->state.history=lsx_sdm_lanes_history(p[c]->state.history,w+c,n);
    p[c]->state.samples+=n;
  }
  return 1;
#else
  (void)l;(void)r;(void)x;(void)y;(void)n;(void)w;(void)ready;return 0;
#endif
}
