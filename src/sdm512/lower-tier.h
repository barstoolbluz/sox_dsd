/* Exact four-path pure-factor planner for lower instruction sets.
 * Arithmetic is in the reference order. Lane order is not a decision key:
 * ties are resolved by the complete unsigned 96-bit decision prefix.
 * Every legal child is checked explicitly (no omitted guard arithmetic).
 * SIMD builds evaluate the four parent lanes in parallel; selection is an
 * exact scalar top-four over the two bit planes. */
#include "../dsd_sdm512.h"
#include <float.h>
#include <math.h>
#include <string.h>
#if defined(__FAST_MATH__) || FLT_RADIX!=2 || DBL_MANT_DIG!=53 || FLT_EVAL_METHOD!=0
#error strict binary64 required
#endif
typedef struct {
  struct {double a[8],g[4],cap[8],v_cap;} c;
  unsigned h,commit,width;
  double safe8[8],factor_d[96],factor_k[96][12];
} beam_cfg;
#include "config-data.h"
#if SDM512_VECTOR
#include <immintrin.h>
typedef __m256d lane4;
#define SPLAT(x) _mm256_set1_pd(x)
#define ADD(a,b) _mm256_add_pd(a,b)
#define SUB(a,b) _mm256_sub_pd(a,b)
#define MUL(a,b) _mm256_mul_pd(a,b)
#define LOAD(x) _mm256_loadu_pd(x)
#define STORE(x,v) _mm256_storeu_pd(x,v)
static unsigned within(lane4 x,double b)
{return (unsigned)_mm256_movemask_pd(_mm256_cmp_pd(_mm256_andnot_pd(SPLAT(-0.),x),SPLAT(b),_CMP_LE_OQ));}
#else
typedef struct {double a[4];} lane4;
static lane4 SPLAT(double x){return (lane4){{x,x,x,x}};}
static lane4 ADD(lane4 a,lane4 b){for(unsigned i=0;i<4;i++)a.a[i]+=b.a[i];return a;}
static lane4 SUB(lane4 a,lane4 b){for(unsigned i=0;i<4;i++)a.a[i]-=b.a[i];return a;}
static lane4 MUL(lane4 a,lane4 b){for(unsigned i=0;i<4;i++)a.a[i]*=b.a[i];return a;}
static lane4 LOAD(const double *x){lane4 a;memcpy(a.a,x,sizeof a.a);return a;}
static void STORE(double *x,lane4 a){memcpy(x,a.a,sizeof a.a);}
static unsigned within(lane4 x,double b){unsigned m=0;for(unsigned i=0;i<4;i++)if(fabs(x.a[i])<=b)m|=1u<<i;return m;}
#endif
#define PMASK UINT32_C(0xfffffff)
static unsigned population(uint32_t x)
{
  /* SWAR: no POPCNT requirement in portable, AVX or AVX2 objects. */
  x-= (x>>1)&UINT32_C(0x55555555);
  x=(x&UINT32_C(0x33333333))+((x>>2)&UINT32_C(0x33333333));
  x=(x+(x>>4))&UINT32_C(0x0f0f0f0f);
  return (x*UINT32_C(0x01010101))>>24;
}
typedef struct {double rank;uint64_t lo,hi;uint32_t hist;unsigned parent,bit;} choice;
static int earlier(const choice *a,const choice *b)
{return a->rank<b->rank || (a->rank==b->rank && (a->hi<b->hi || (a->hi==b->hi && a->lo<b->lo)));}
int SDM512_ENTRY(const lsx_sdm512_state *st,const double *x,uint64_t chosen[2],uint64_t *nodes,unsigned *failed_depth)
{
  const beam_cfg *c=&r15_config;
  lane4 s[8],cost=SPLAT(0.);
  uint64_t lo[4]={0},hi[4]={0};uint32_t hist[4];unsigned n=1;
  for(unsigned j=0;j<8;j++)s[j]=SPLAT(st->z[j]);
  for(unsigned i=0;i<4;i++)hist[i]=st->history;
  for(unsigned depth=0;depth<96;depth++){
    lane4 v=SPLAT(x[depth]),t=SPLAT(0.),common[8],d[2],rank[2];
    for(unsigned j=0;j<8;j++){
      lane4 z=MUL(SPLAT(c->c.a[j]),s[j]);
      v=ADD(v,z);t=ADD(t,MUL(SPLAT(c->factor_k[depth][j]),z));
    }
    lane4 base=ADD(SUB(s[0],MUL(SPLAT(c->c.g[0]),s[1])),SPLAT(x[depth]));
    unsigned valid=((1u<<n)-1)&within(v,c->c.v_cap);
    for(unsigned j=1;j<8;j++){
      common[j]=ADD(s[j],s[j-1]);
      if(!(j&1))common[j]=SUB(common[j],MUL(SPLAT(c->c.g[j/2]),s[j+1]));
      valid&=within(common[j],c->c.cap[j]);
    }
    unsigned ok[2];double r[2][4],d0[2][4],coords[8][4];
    for(unsigned b=0;b<2;b++){
      lane4 y=SPLAT(b?1.:-1.),q=ADD(SUB(y,v),t);
      d[b]=SUB(base,y);rank[b]=ADD(cost,MUL(MUL(SPLAT(c->factor_d[depth]),q),q));
      ok[b]=valid&within(d[b],c->c.cap[0]);STORE(r[b],rank[b]);STORE(d0[b],d[b]);
    }
    uint32_t next_hist[4];
    unsigned pop_ok[2]={15u,15u};
#if SDM512_AVX2
    /* Both bit planes' history/population evaluated as eight 32-bit lanes. */
    __m128i h=_mm_loadu_si128((const __m128i *)hist);
    h=_mm_and_si128(_mm_slli_epi32(h,1),_mm_set1_epi32(PMASK));
    _mm_storeu_si128((__m128i *)next_hist,h);
    if(st->samples+depth>=27){
      __m256i q=_mm256_inserti128_si256(_mm256_castsi128_si256(h),_mm_or_si128(h,_mm_set1_epi32(1)),1);
      q=_mm256_sub_epi32(q,_mm256_and_si256(_mm256_srli_epi32(q,1),_mm256_set1_epi32(0x55555555)));
      q=_mm256_add_epi32(_mm256_and_si256(q,_mm256_set1_epi32(0x33333333)),_mm256_and_si256(_mm256_srli_epi32(q,2),_mm256_set1_epi32(0x33333333)));
      q=_mm256_and_si256(_mm256_add_epi32(q,_mm256_srli_epi32(q,4)),_mm256_set1_epi32(0x0f0f0f0f));
      q=_mm256_srli_epi32(_mm256_mullo_epi32(q,_mm256_set1_epi32(0x01010101)),24);
      __m256i valid_pop=_mm256_and_si256(_mm256_cmpgt_epi32(q,_mm256_set1_epi32(3)),_mm256_cmpgt_epi32(_mm256_set1_epi32(25),q));
      unsigned m=(unsigned)_mm256_movemask_ps(_mm256_castsi256_ps(valid_pop));
      pop_ok[0]=m&15;pop_ok[1]=m>>4;
    }
#else
    for(unsigned i=0;i<n;i++){
      next_hist[i]=(hist[i]<<1)&PMASK;
      if(st->samples+depth>=27){unsigned pc=population(next_hist[i]);
        if(pc<4||pc>24)pop_ok[0]&=~(1u<<i);
        if(pc<3||pc>23)pop_ok[1]&=~(1u<<i);
      }
    }
#endif
    ok[0]&=pop_ok[0];ok[1]&=pop_ok[1];
    choice best[4];unsigned nb=0;
    *nodes+=2*n;
    for(unsigned b=0;b<2;b++)for(unsigned i=0;i<n;i++)if(ok[b]&(1u<<i)){
      uint32_t h=next_hist[i]|b;
      choice q={r[b][i],lo[i],hi[i],h,i,b};
      if(b){if(depth<64)q.lo|=UINT64_C(1)<<depth;else q.hi|=UINT64_C(1)<<(depth-64);}
      unsigned k=nb;
      if(k==4){if(!earlier(&q,&best[3]))continue;k=3;}else nb++;
      while(k&&earlier(&q,&best[k-1])){best[k]=best[k-1];--k;}best[k]=q;
    }
    if(!nb){*failed_depth=depth;return LSX_SDM512_EXHAUSTED;}
    if(depth==95){chosen[0]=best[0].lo;chosen[1]=best[0].hi;return LSX_SDM512_OK;}
    for(unsigned j=1;j<8;j++)STORE(coords[j],common[j]);
    double rr[4]={0},next[8][4]={{0}};
    for(unsigned i=0;i<nb;i++){
      choice *q=&best[i];rr[i]=q->rank;lo[i]=q->lo;hi[i]=q->hi;hist[i]=q->hist;
      next[0][i]=d0[q->bit][q->parent];for(unsigned j=1;j<8;j++)next[j][i]=coords[j][q->parent];
    }
    cost=LOAD(rr);for(unsigned j=0;j<8;j++)s[j]=LOAD(next[j]);n=nb;
  }
  return LSX_SDM512_INTERNAL;
}
