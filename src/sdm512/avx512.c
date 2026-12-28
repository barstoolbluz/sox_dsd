/* The active R15 network planner, compiled with the original R15 defines.
 * The reference command-line entry points are not part of the SoX API. */
#define BEAM_TEST
#include "reference/beam.c"
#include "../dsd_sdm512.h"
#include "config-data.h"
int lsx_sdm512_avx512_plan(const lsx_sdm512_state *st,const double *x,
    uint64_t chosen[2],uint64_t *nodes,unsigned *depth)
{
  beam_state s={0};
  memcpy(s.s.s,st->z,sizeof st->z);
  s.hist=st->history;
  int rc=plan(&r15_config,&s,x,st->samples,chosen,nodes,depth);
  return rc==1?LSX_SDM512_OK:rc==0?LSX_SDM512_EXHAUSTED:LSX_SDM512_INTERNAL;
}

/* R11/R15 ordered committed arithmetic; identical to the native full-commit
 * loop, except that errors return to the caller and EOF commits a prefix. */
int lsx_sdm512_avx512_commit(lsx_sdm512_state *st,const double *x,
    const uint64_t chosen[2],size_t n,int8_t *out)
{
  const beam_cfg *c=&r15_config;
  __m512d z=_mm512_loadu_pd(st->z),aa=_mm512_loadu_pd(c->c.a),caps=_mm512_loadu_pd(c->c.cap);
  const __m512i prev=_mm512_setr_epi64(0,0,1,2,3,4,5,6),next=_mm512_setr_epi64(1,0,3,0,5,0,7,0);
  const __m512d gg=_mm512_setr_pd(c->c.g[0],0.,c->c.g[1],0.,c->c.g[2],0.,c->c.g[3],0.);
  for(size_t j=0;j<n;j++){
    unsigned bit=getbit(chosen,(unsigned)j);int y=bit?1:-1;double prod[8];
    _mm512_storeu_pd(prod,_mm512_mul_pd(aa,z));
    double v=x[j];for(unsigned k=0;k<8;k++)v=v+prod[k];
    __m512d r=_mm512_mask_add_pd(z,0xfe,z,_mm512_permutexvar_pd(prev,z));
    r=_mm512_mask_sub_pd(r,0x55,r,_mm512_mul_pd(gg,_mm512_permutexvar_pd(next,z)));
    r=_mm512_mask_add_pd(r,1,r,_mm512_set1_pd(x[j]));r=_mm512_mask_sub_pd(r,1,r,_mm512_set1_pd((double)y));
    __m512d mag=_mm512_andnot_pd(_mm512_set1_pd(-0.),r);
    if(!(fabs(v)<=c->c.v_cap)||_mm512_cmp_pd_mask(mag,caps,_CMP_LE_OQ)!=255)return LSX_SDM512_INTERNAL;
    z=r;st->history=((st->history<<1)|bit)&PMASK;out[j]=(int8_t)y;
  }
  _mm512_storeu_pd(st->z,z);st->samples+=n;
  return LSX_SDM512_OK;
}
