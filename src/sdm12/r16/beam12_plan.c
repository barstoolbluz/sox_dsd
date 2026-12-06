#define _GNU_SOURCE
#include <stdatomic.h>
/* Frozen DSD64 predictive controller fast path. R7 handles generic
 * configurations, out-of-domain plans and ambiguous refined cutoffs. */
#include "beam12.h"
#include <float.h>
#include <fenv.h>
#include <math.h>
#include <limits.h>
#include <string.h>
#if defined(__SSE2__)
#include <xmmintrin.h>
#endif
#if defined(__FAST_MATH__) || FLT_RADIX != 2 || DBL_MANT_DIG != 53 || DBL_MAX_EXP != 1024 || FLT_EVAL_METHOD != 0 || CHAR_BIT != 8
#error Unsupported arithmetic
#endif
/* Child slots are rank and rank+32. Siblings share the eleven upper
 * states, the rounded first-state base (before subtracting q), and the
 * negative child's 27 history bits and population count, packed into
 * one 32-bit word. The selected sign bit lives in the child ID; the
 * root uses the same encoding for its existing history. */
typedef struct {
 /* Align private beam rows; all 8-lane loads stay within cache lines. */
 _Alignas(64) double upper[11][32]; double s0[32], cost[64];
 uint32_t population[32];
} Layer;
_Static_assert(_Alignof(Layer) >= 64 && sizeof(Layer) % 64 == 0, "beam layer alignment and stride");
static int env(void){
 if(fegetround()!=FE_TONEAREST)return 0;
#if defined(__SSE2__)
 if((_mm_getcsr()&0xe040u)!=0||(_mm_getcsr()&0x1f80u)!=0x1f80u)return 0;
#endif
 volatile double normal=DBL_MIN,half=.5,tiny=0x1p-1074;return normal*half==0x1p-1023 && tiny+tiny==0x1p-1073;
}
static int overlap(const void *a,size_t na,const void *b,size_t nb){
 uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;if(!na||!nb)return 0;if(na>UINTPTR_MAX-x||nb>UINTPTR_MAX-y)return 1;return x<y+nb&&y<x+na;
}
static unsigned popcount(uint32_t x){unsigned n=0;while(x){x&=x-1;n++;}return n;}
static int cfg(const BeamConfig *p){
 if(!p||p->h<1||p->h>64||p->w<1||p->w>64||p->stride<1||p->stride>p->h||p->pn>16||!isfinite(p->lambda)||p->lambda<0||!isfinite(p->elimit)||p->elimit<=0)return 0;
 if(p->d[0]!=1||p->k[0]!=0||p->k[1]!=0||p->c[0]!=0||p->k[11]!=0)return 0;
 for(int i=0;i<12;i++){if(!isfinite(p->a[i])||!isfinite(p->d[i])||!isfinite(p->c[i])||!isfinite(p->k[i]))return 0;for(unsigned j=0;j<p->pn;j++)if(!isfinite(p->proj[j][i]))return 0;}
 return 1;
}
int beam12_init(BeamState *s){if(!s)return BEAM_ARGUMENT;if(!env())return BEAM_ENV;memset(s,0,sizeof(*s));s->magic=BEAM12_MAGIC;return 0;}
int beam12_validate(const BeamState *s){
 if(!s||s->magic!=BEAM12_MAGIC||s->samples>INT64_MAX||s->status>BEAM_INVARIANT||s->rolling>0xfffffffu||s->pop!=popcount(s->rolling)||s->changed>s->samples||s->maxrun>s->samples||s->run>s->maxrun||s->sum>(int64_t)s->samples||s->sum<-(int64_t)s->samples||s->old<-1||s->old>1||(!s->samples&&(s->old||s->run))||(s->samples&&(!s->old||!s->run)))return BEAM_STATE;
 if(!isfinite(s->qmax)||s->qmax<0||!isfinite(s->esum)||s->esum<0||!isfinite(s->emax)||s->emax<0||!isfinite(s->s0min)||!isfinite(s->s0max)||s->s0min>0||s->s0max<0||s->s[0]<s->s0min||s->s[0]>s->s0max||fabs(s->s[0])>6)return BEAM_STATE;
 for(int i=0;i<12;i++)if(!isfinite(s->s[i])||!isfinite(s->maxabs[i])||fabs(s->s[i])>s->maxabs[i])return BEAM_STATE;
 return 0;
}
static inline double dot(const double *a,const double *s,double x){for(int i=0;i<12;i++)x=x+a[i]*s[i];return x;}
/* The authoritative arithmetic graph is unchanged. Vector lanes are
 * different state coordinates, not different operations on one value. */
#include <immintrin.h>
#include "exact_next.h"
#include <immintrin.h>
#include "rank4_tables.h"
#include "frozen.h"
#include "tail_transposed.h"
#include "physical_r.h"
#include "guard_schedule.h"
/* The guarded surrogate score is in [0,255). The upper 26 bits encode
 * floor(score * 2^18); the low six bits encode the unique physical slot.
 * Scores are ordered only at the retained-set and final-winner boundaries. */
#define BIN_SCALE 262144.
#define SCORE_LIMIT 255.
typedef __m512i Keys;
typedef struct {Keys blocks[4];unsigned n;} Selection;
static inline Keys empty_keys(void){return _mm512_set1_epi32(-1);}
#define STAGE32(SHUFFLE, MASK) do{Keys b=(SHUFFLE);a=_mm512_mask_max_epu32(_mm512_min_epu32(a,b),MASK,a,b);}while(0)
static inline Keys merge16(Keys a){
 STAGE32(_mm512_shuffle_i32x4(a,a,0x4e),0xff00);
 STAGE32(_mm512_shuffle_i32x4(a,a,0xb1),0xf0f0);
 STAGE32(_mm512_shuffle_epi32(a,(_MM_PERM_ENUM)0x4e),0xcccc);
 STAGE32(_mm512_shuffle_epi32(a,(_MM_PERM_ENUM)0xb1),0xaaaa);
 return a;
}
static inline Keys sort16(Keys a){
 STAGE32(_mm512_shuffle_epi32(a,(_MM_PERM_ENUM)0xb1),0x6666);
 STAGE32(_mm512_shuffle_epi32(a,(_MM_PERM_ENUM)0x4e),0x3c3c);
 STAGE32(_mm512_shuffle_epi32(a,(_MM_PERM_ENUM)0xb1),0x5a5a);
 STAGE32(_mm512_shuffle_i32x4(a,a,0xb1),0x0ff0);
 STAGE32(_mm512_shuffle_epi32(a,(_MM_PERM_ENUM)0x4e),0x33cc);
 STAGE32(_mm512_shuffle_epi32(a,(_MM_PERM_ENUM)0xb1),0x55aa);
 return merge16(a);
}
#undef STAGE32
static inline Keys reverse16(Keys a){return _mm512_shuffle_i32x4(_mm512_shuffle_epi32(a,(_MM_PERM_ENUM)0x1b),_mm512_shuffle_epi32(a,(_MM_PERM_ENUM)0x1b),0x1b);}
/* Refine coarse key with the omitted projection energy. All eight
 * rows fit in one vector. The dyadic bin error and FP residual are
 * enclosed by a conservative margin of four fine bins. */
#define REFINED_MARGIN (4./BIN_SCALE)
#define V_GUARD 0x1p-25
#define EXTRA_BINS 4u
static inline double refined_score(const BeamConfig *p,const Layer *d,uint32_t key){
 unsigned ci=p==&frozen_configs[1],idx=key&31;const Surrogate *sur=&surrogates[ci];
 __m512d z=_mm512_setzero_pd();
 for(unsigned k=SURROGATE_RANK;k<12;k++)z=_mm512_fmadd_pd(_mm512_set1_pd(d->upper[sur->perm[k]-1][idx]),_mm512_loadu_pd(tail_transposed[ci][k-SURROGATE_RANK]),z);
 double energy=_mm512_reduce_add_pd(_mm512_mul_pd(z,z));
 return (double)(key>>6)*(1./BIN_SCALE)+p->lambda*energy;
}
/* Noncontracted full reference objective on speculative states. The
 * R8 full-score perturbation bound M applies (including state/cost error).
 * Do not use this to resolve a boundary unless its gap is strictly > 2^-19. */
#define FULL_MARGIN 0x1p-19
static __attribute__((noinline)) double full_score(const BeamConfig *p,const Layer *d,unsigned id){
 unsigned idx=id&31;double s[12];s[0]=d->s0[idx]-((id&32)?1.:-1.);
 for(unsigned k=1;k<12;k++)s[k]=d->upper[k-1][idx];
 double energy=0.;for(unsigned j=0;j<p->pn;j++){double z=dot(p->proj[j],s,0.);energy+=z*z;}
 return d->cost[id]+p->lambda*energy;
}
/* The unordered beam represents exactly the same set when the boundary is
 * certified strict. Intermediate rank is immaterial until an exact tie at
 * the cutoff or final winner. Such a tie restarts the uncommitted plan. */
static inline void map16(Keys v,uint8_t *out){
 _mm_storeu_si128((__m128i*)(void*)out,_mm512_cvtepi32_epi8(_mm512_and_si512(v,_mm512_set1_epi32(63))));
}
static inline int select_final(const BeamConfig *p,const Layer *paths,Selection *sel,unsigned nb,unsigned T,uint8_t *order){
 Keys mins=empty_keys();for(unsigned k=0;k<nb;k++)mins=_mm512_min_epu32(mins,sel->blocks[k]);uint32_t low=_mm512_reduce_min_epu32(mins);
 if(low==UINT32_MAX)return 0;
 /* Only keys close to the smallest approximate bin can win. */
 unsigned id=low&63;uint32_t limit=((low>>6)+T)*64+63;double best=0.;unsigned tied=0,used=0;unsigned candidates=0;for(unsigned k=0;k<nb;k++)candidates+=__builtin_popcount(_mm512_cmp_epu32_mask(sel->blocks[k],_mm512_set1_epi32(limit),_MM_CMPINT_LE));if(candidates==1){order[0]=id;return 1;}
 for(unsigned k=0;k<nb;k++){
  unsigned near=_mm512_cmp_epu32_mask(sel->blocks[k],_mm512_set1_epi32(limit),_MM_CMPINT_LE);
  if(!near)continue;
  uint32_t keys[16];_mm512_storeu_si512(keys,sel->blocks[k]);
  while(near){unsigned j=__builtin_ctz(near);near&=near-1;unsigned a=keys[j]&63;double e=refined_score(p,paths,keys[j]);if(!used){best=e;id=a;tied=0;}else if(e<best){tied=(best-e<=REFINED_MARGIN);best=e;id=a;}else if(e-best<=REFINED_MARGIN)tied=1;used++;}
 }
 if(tied){
  used=0;tied=0;
  for(unsigned k=0;k<nb;k++){
   unsigned near=_mm512_cmp_epu32_mask(sel->blocks[k],_mm512_set1_epi32(limit),_MM_CMPINT_LE);
   uint32_t keys[16];_mm512_storeu_si512(keys,sel->blocks[k]);
   while(near){unsigned j=__builtin_ctz(near);near&=near-1;unsigned a=keys[j]&63;double e=full_score(p,paths,a);if(!isfinite(e))return 0;if(!used){best=e;id=a;}else if(e<best){tied=(best-e<=FULL_MARGIN);best=e;id=a;}else if(e-best<=FULL_MARGIN)tied=1;used++;}
  }
  if(tied)return 0;
 }
 order[0]=id;return 1;
}

static inline int refine_cutoff(const BeamConfig *p,const Layer *paths,Selection *sel,unsigned low,unsigned high,unsigned T,uint8_t *order){
 unsigned pos=0,n=0;double scores[64];unsigned ids[64];
 /* lo is the smallest omitted bin and hi the largest retained bin.
  * A bin below lo-T cannot be displaced by any omitted candidate; a
  * bin above hi+T cannot displace any initially retained candidate.
  * The intervening candidates are the only ones needing exact scores. */
 unsigned lo=high>>6,hi=low>>6;
 for(unsigned k=0;k<4;k++){
  Keys key=sel->blocks[k],bins=_mm512_srli_epi32(key,6);
  unsigned known=lo>T?_mm512_cmp_epu32_mask(bins,_mm512_set1_epi32(lo-T),_MM_CMPINT_LT):0;
  unsigned amb=_mm512_cmp_epu32_mask(bins,_mm512_set1_epi32(hi+T),_MM_CMPINT_LE)&~known;
  if(known){map16(_mm512_maskz_compress_epi32(known,key),order+pos);pos+=__builtin_popcount(known);}
  if(amb){uint32_t keys[16];_mm512_storeu_si512(keys,key);while(amb){unsigned j=__builtin_ctz(amb);amb&=amb-1;unsigned id=keys[j]&63;double e=refined_score(p,paths,keys[j]);unsigned l=n++;while(l&&e<scores[l-1]){scores[l]=scores[l-1];ids[l]=ids[l-1];l--;}scores[l]=e;ids[l]=id;}}
 }
 if(pos>32||n<32-pos)return 0;
 unsigned take=32-pos;
 if(take&&take<n&&scores[take]-scores[take-1]<=REFINED_MARGIN){
  for(unsigned j=0;j<n;j++){
   unsigned id=ids[j],l=j;double e=full_score(p,paths,id);if(!isfinite(e))return 0;
   while(l&&e<scores[l-1]){scores[l]=scores[l-1];ids[l]=ids[l-1];l--;}
   scores[l]=e;ids[l]=id;
  }
  if(scores[take]-scores[take-1]<=FULL_MARGIN)return 0;
 }
 for(unsigned j=0;j<take;j++)order[pos+j]=(uint8_t)ids[j];
 return 1;
}

static inline int partition(const BeamConfig *p,const Layer *paths,Selection *sel,unsigned nb,unsigned T,uint8_t *order){
 if(sel->n<=32){unsigned pos=0;for(unsigned k=0;k<nb;k++){Keys v=sel->blocks[k];unsigned mask=_mm512_cmpneq_epi32_mask(v,empty_keys());map16(_mm512_maskz_compress_epi32(mask,v),order+pos);pos+=__builtin_popcount(mask);}return 1;}
 /* Four blocks (including any sentinel padding) are initialized.
  * Sort each half of 32 in opposite directions. Pairwise minima are
  * the low 32 keys, without the last two bitonic merge levels. */
 Keys v0=sel->blocks[0],v1=sel->blocks[1],v2=sel->blocks[2],v3=sel->blocks[3];
 uint32_t low,high;
 
 v0=sort16(v0);v1=reverse16(sort16(v1));v2=sort16(v2);v3=reverse16(sort16(v3));
 Keys a=_mm512_min_epu32(v0,v1),b=_mm512_max_epu32(v0,v1);v0=merge16(a);v1=merge16(b);
 a=_mm512_min_epu32(v2,v3);b=_mm512_max_epu32(v2,v3);v2=reverse16(merge16(b));v3=reverse16(merge16(a));
 a=_mm512_min_epu32(v0,v2);b=_mm512_min_epu32(v1,v3);
 Keys hi0=_mm512_max_epu32(v0,v2),hi1=_mm512_max_epu32(v1,v3);
 low=_mm512_reduce_max_epu32(_mm512_max_epu32(a,b));high=_mm512_reduce_min_epu32(_mm512_min_epu32(hi0,hi1));
 if((high>>6)-(low>>6)<=T)return refine_cutoff(p,paths,sel,low,high,T,order);
 map16(a,order);map16(b,order+16);return 1;
}

static inline int population(uint32_t rolling,uint32_t pop,int q,uint64_t sample,uint32_t *r,uint32_t *p){*p=pop-((rolling>>27)&1u)+(q>0);*r=((rolling<<1)|(q>0))&0xfffffffu;return sample<27||(*p>=4&&*p<=24);}
#include "commit_batch.h"

#define LANES 8
typedef __m512d Vec;
typedef __m512i Int;
static inline Vec splat(double x){return _mm512_set1_pd(x);}
static inline Int isplat(uint64_t x){return _mm512_set1_epi64((long long)x);}
static inline Vec absvec(Vec x){return _mm512_andnot_pd(splat(-0.),x);}
static inline Vec plus(Vec a,Vec b){return _mm512_add_pd(a,b);}
static inline Vec minus(Vec a,Vec b){return _mm512_sub_pd(a,b);}
static inline Vec mul(Vec a,Vec b){return _mm512_mul_pd(a,b);}


static inline Vec gather_upper32(const double *a,Int idx){
 Vec lo=_mm512_permutex2var_pd(_mm512_loadu_pd(a),idx,_mm512_loadu_pd(a+8));
 Vec hi=_mm512_permutex2var_pd(_mm512_loadu_pd(a+16),idx,_mm512_loadu_pd(a+24));
 return _mm512_mask_blend_pd(_mm512_test_epi64_mask(idx,isplat(16)),lo,hi);
}
static inline Vec gather_child32(const double *a,Int ids){
 Vec lo=gather_upper32(a,ids),hi=gather_upper32(a+32,ids);
 return _mm512_mask_blend_pd(_mm512_test_epi64_mask(ids,isplat(32)),lo,hi);
}
#include "packed_population.h"
#include "asm_hot.h"

static inline __attribute__((always_inline)) int group(const BeamConfig *p,const Surrogate *sur,const Layer *parents,const uint8_t *order,unsigned i,unsigned n,double x,uint64_t sample,unsigned depth,int need_score,Layer *dest,Selection *sel,unsigned guard_mode,unsigned *probe_ok){
 unsigned active=(1u<<n)-1u;
 Int ids=_mm512_cvtepu8_epi64(_mm_loadl_epi64((const __m128i*)(const void*)(order+i))),idx=ids;
 Vec a[12],t[12],v=splat(x),zero=splat(0.);
 unsigned plusbit=_mm512_test_epi64_mask(ids,isplat(32));
 unsigned h=_mm512_test_epi64_mask(idx,isplat(16))&active,l=_mm512_test_epi64_mask(idx,isplat(8))&active;
 Vec base;__m256i basepop;unsigned first=0,second=0;Int perm=idx;int two=1;
 if(!h||h==active){first=h?16:0;second=first+8;}
 else if(!l||l==active){first=l?8:0;second=first+16;perm=_mm512_or_si512(_mm512_and_si512(idx,isplat(7)),_mm512_srli_epi64(_mm512_and_si512(idx,isplat(16)),1));}
 else if(h==l||h==(active&~l)){first=h==l?0:8;second=h==l?24:16;perm=_mm512_or_si512(_mm512_and_si512(idx,isplat(7)),_mm512_srli_epi64(_mm512_and_si512(idx,isplat(16)),1));}
 else two=0;
 if(two){
#define GATHER2(row) _mm512_permutex2var_pd(_mm512_loadu_pd((row)+first),perm,_mm512_loadu_pd((row)+second))
  base=GATHER2(parents->s0);if(!need_score)for(unsigned k=1;k<12;k++)a[k]=GATHER2(parents->upper[k-1]);
#undef GATHER2
 }else{
  base=gather_upper32(parents->s0,idx);
#if defined(R16_FULL)
  if(!need_score)
#endif
  for(unsigned k=1;k<12;k++)a[k]=gather_upper32(parents->upper[k-1],idx);
 }
 basepop=gather_population(parents->population,idx);
 a[0]=depth?minus(base,_mm512_mask_blend_pd(plusbit,splat(-1.),splat(1.))):base;
 /* Fused speculative comparator and upper recurrence; the exact first
  * coordinate and all committed arithmetic remain noncontracted. */
 t[0]=plus(a[0],splat(x));
 const double (*r)[12]=physical_r[sur==&surrogates[1]];
 Vec z0=zero,z1=zero,z2=zero,z3=zero;
#if defined(R16_DIRECT)
 /* Only the two guarded coordinates remain live. Writes target the next
  * private layer, never committed state. The entire layer is discarded
  * on guard failure; no child from a group with zero legal children can
  * be selected. Inactive lanes are not part of the certified beam. */
 int early=need_score && guard_mode==2;
 if(early){
  if(two)asm_hot_direct(p,r,parents->upper[0]+first,parents->upper[0]+second,perm,a[0],v,t,&v,&z0,&z1,&z2,&z3,dest->upper[0]+i);
  else asm_hot_directfull(p,r,parents->upper[0],parents->upper[0]+8,idx,_mm512_test_epi64_mask(idx,isplat(16)),a[0],v,t,&v,&z0,&z1,&z2,&z3,dest->upper[0]+i);
 }else
#endif
 if(two && need_score){
  asm_hot(p,r,parents->upper[0]+first,parents->upper[0]+second,perm,a[0],v,t,&v,&z0,&z1,&z2,&z3);
 }
#if defined(R16_FULL)
 else if(need_score){
  asm_hot_full(p,r,parents->upper[0],parents->upper[0]+8,idx,_mm512_test_epi64_mask(idx,isplat(16)),a[0],v,t,&v,&z0,&z1,&z2,&z3);
 }
#endif
 else{
 for(unsigned k=0;k<12;k++)v=_mm512_fmadd_pd(splat(p->a[k]),a[k],v);
 /* Interleave four projection accumulators with the existing recurrence.
  * Only the projection term order changes; the 128u norm enclosure covers it. */
 #define ROW(J,K) if(r[J][K]!=0.)z##J=_mm512_fmadd_pd(splat(r[J][K]),t[K],z##J)
 #define STEP(K) do{if(need_score){ROW(0,K);ROW(1,K);ROW(2,K);ROW(3,K);}}while(0)
 t[1]=_mm512_fmadd_pd(splat(p->c[1]),a[0],mul(splat(p->d[1]),a[1]));STEP(1);
 t[2]=_mm512_fmadd_pd(splat(p->c[2]),a[1],mul(splat(p->d[2]),a[2]));t[2]=_mm512_fnmadd_pd(splat(p->k[2]),a[3],t[2]);STEP(2);
 t[3]=_mm512_fmadd_pd(splat(p->c[3]),a[2],mul(splat(p->d[3]),a[3]));STEP(3);
 t[4]=_mm512_fmadd_pd(splat(p->c[4]),a[3],mul(splat(p->d[4]),a[4]));t[4]=_mm512_fnmadd_pd(splat(p->k[4]),a[5],t[4]);STEP(4);
 t[5]=_mm512_fmadd_pd(splat(p->c[5]),a[4],mul(splat(p->d[5]),a[5]));STEP(5);
 t[6]=_mm512_fmadd_pd(splat(p->c[6]),a[5],mul(splat(p->d[6]),a[6]));t[6]=_mm512_fnmadd_pd(splat(p->k[6]),a[7],t[6]);STEP(6);
 t[7]=_mm512_fmadd_pd(splat(p->c[7]),a[6],mul(splat(p->d[7]),a[7]));STEP(7);
 t[8]=_mm512_fmadd_pd(splat(p->c[8]),a[7],mul(splat(p->d[8]),a[8]));t[8]=_mm512_fnmadd_pd(splat(p->k[8]),a[9],t[8]);STEP(8);
 t[9]=_mm512_fmadd_pd(splat(p->c[9]),a[8],mul(splat(p->d[9]),a[9]));STEP(9);
 t[10]=_mm512_fmadd_pd(splat(p->c[10]),a[9],mul(splat(p->d[10]),a[10]));t[10]=_mm512_fnmadd_pd(splat(p->k[10]),a[11],t[10]);STEP(10);
 t[11]=_mm512_fmadd_pd(splat(p->c[11]),a[10],mul(splat(p->d[11]),a[11]));STEP(11);
 #undef STEP
 #undef ROW
 }
 Vec tm=minus(t[0],splat(-1.)),tp=minus(t[0],splat(1.));
 Vec em=absvec(minus(splat(-1.),v)),ep=absvec(minus(splat(1.),v));
 /* Root and previous-layer guards bound every active parent. A failure
  * here discards the speculative plan before any output is committed.
  * The R8 certificate bounds the speculative rounding error. */
 unsigned domain=active;
 for(unsigned k=1;k<3;k++)domain&=_mm512_cmp_pd_mask(absvec(t[k]),splat(state_bounds[k]),_CMP_LE_OQ);
 if(domain!=active)return 0;
 if(guard_mode!=2){
  unsigned tight=active;
  if(guard_mode==1&&*probe_ok){
   for(unsigned k=3;k<12;k++)tight&=_mm512_cmp_pd_mask(absvec(t[k]),splat(guard_tight[k]),_CMP_LE_OQ);
   if(tight!=active)*probe_ok=0;
  }
  if(guard_mode==0||!*probe_ok){
   for(unsigned k=3;k<12;k++)domain&=_mm512_cmp_pd_mask(absvec(t[k]),splat(state_bounds[k]),_CMP_LE_OQ);
   if(domain!=active)return 0;
  }
 }
 /* Both error-cap intervals have endpoints with magnitude .75 or 2.75.
  * An uncertain classification restarts this entire uncommitted plan. */
 Vec av=absvec(v);unsigned near=_mm512_cmp_pd_mask(absvec(minus(av,splat(.75))),splat(V_GUARD),_CMP_LE_OQ)|_mm512_cmp_pd_mask(absvec(minus(av,splat(2.75))),splat(V_GUARD),_CMP_LE_OQ);if(near&active)return 0;
 unsigned okm=active&_mm512_cmp_pd_mask(em,splat(p->elimit),_CMP_LE_OQ)&_mm512_cmp_pd_mask(tm,splat(6.),_CMP_LE_OQ);
 unsigned okp=active&_mm512_cmp_pd_mask(ep,splat(p->elimit),_CMP_LE_OQ)&_mm512_cmp_pd_mask(tp,splat(-6.),_CMP_GE_OQ);
 __m256i packed=advance_population(basepop,plusbit);
 if(sample>=27){__m256i pm=_mm256_srli_epi32(packed,27);okm&=population_interval(pm,4);okp&=population_interval(pm,3);}
 if(!(okm|okp)){sel->blocks[i/8]=empty_keys();return 1;}
#if defined(R16_DIRECT)
 if(!early)
#endif
 for(unsigned k=1;k<12;k++)_mm512_storeu_pd(dest->upper[k-1]+i,t[k]);
 Vec oldcost;if(two){Vec lo=_mm512_permutex2var_pd(_mm512_loadu_pd(parents->cost+first),perm,_mm512_loadu_pd(parents->cost+second));Vec hi=_mm512_permutex2var_pd(_mm512_loadu_pd(parents->cost+32+first),perm,_mm512_loadu_pd(parents->cost+32+second));oldcost=_mm512_mask_blend_pd(plusbit,lo,hi);}else oldcost=gather_child32(parents->cost,ids);
 Vec om=_mm512_max_pd(minus(em,splat(1.)),zero),op=_mm512_max_pd(minus(ep,splat(1.)),zero);
 Vec cm=_mm512_fmadd_pd(mul(splat(4.),om),om,_mm512_fmadd_pd(em,em,oldcost));
 Vec cp=_mm512_fmadd_pd(mul(splat(4.),op),op,_mm512_fmadd_pd(ep,ep,oldcost));
 _mm512_storeu_pd(dest->s0+i,t[0]);
 _mm512_storeu_pd(dest->cost+i,cm);_mm512_storeu_pd(dest->cost+32+i,cp);
 _mm256_storeu_si256((__m256i*)(void*)(dest->population+i),packed);
 __m256i ord=_mm256_add_epi32(_mm256_set1_epi32(i),_mm256_setr_epi32(0,1,2,3,4,5,6,7));
 __m256i bm=_mm256_setzero_si256(),bp=bm;
 if(need_score){
  Vec shared=_mm512_fmadd_pd(z3,z3,_mm512_fmadd_pd(z2,z2,mul(z1,z1)));Vec am=_mm512_fmadd_pd(splat(r[0][0]),tm,z0),ap=_mm512_fmadd_pd(splat(r[0][0]),tp,z0);Vec sm=plus(cm,mul(splat(p->lambda),_mm512_fmadd_pd(am,am,shared))),sp=plus(cp,mul(splat(p->lambda),_mm512_fmadd_pd(ap,ap,shared)));
  if((okm&~_mm512_cmp_pd_mask(sm,splat(SCORE_LIMIT),_CMP_LT_OQ))||(okp&~_mm512_cmp_pd_mask(sp,splat(SCORE_LIMIT),_CMP_LT_OQ)))return 0;
  bm=_mm512_maskz_cvttpd_epu32(okm,_mm512_maskz_mul_pd(okm,sm,splat(BIN_SCALE)));bp=_mm512_maskz_cvttpd_epu32(okp,_mm512_maskz_mul_pd(okp,sp,splat(BIN_SCALE)));
 }
 __m256i km=_mm256_mask_mov_epi32(_mm256_set1_epi32(-1),okm,_mm256_or_si256(_mm256_slli_epi32(bm,6),ord));
 __m256i kp=_mm256_mask_mov_epi32(_mm256_set1_epi32(-1),okp,_mm256_or_si256(_mm256_slli_epi32(bp,6),_mm256_or_si256(ord,_mm256_set1_epi32(32))));
 sel->blocks[i/8]=_mm512_inserti64x4(_mm512_castsi256_si512(km),kp,1);
 sel->n+=(unsigned)__builtin_popcount(okm)+(unsigned)__builtin_popcount(okp);return 1;
}
extern int beam12_rank4_process(const BeamConfig *,BeamState *,const double *,size_t,size_t,int8_t *,size_t *);
#ifdef BEAM8_STATS
uint64_t beam8_retries,beam8_plans,beam8_tie_retries;
#endif
static int admission(const BeamConfig *p,BeamState *s,const double *in,size_t available,size_t commit,int8_t *out,size_t *done){
 if(!cfg(p)||!s||!in||!out||!done||available>SIZE_MAX/8||commit>available||available-commit<p->h-1||commit>INT64_MAX)return BEAM_ARGUMENT;
 if(overlap(s,sizeof(*s),in,available*8)||overlap(s,sizeof(*s),out,commit)||overlap(p,sizeof(*p),s,sizeof(*s))||overlap(p,sizeof(*p),out,commit)||overlap(in,available*8,out,commit)||overlap(done,sizeof(*done),p,sizeof(*p))||overlap(done,sizeof(*done),s,sizeof(*s))||overlap(done,sizeof(*done),in,available*8)||overlap(done,sizeof(*done),out,commit))return BEAM_ARGUMENT;
 *done=0;if(!env())return BEAM_ENV;if(beam12_validate(s)||s->status||commit>(uint64_t)INT64_MAX-s->samples||s->samples+commit>(UINT64_MAX/(2*64*64)))return BEAM_STATE;
 for(size_t i=0;i<available;i++)if(!isfinite(in[i])||fabs(in[i])>.5+0x1p-28)return BEAM_INPUT;
 return 0;
}

/* Pure R8 plan. The only plan-root inputs are the exact state words,
 * population history and absolute sample index. No committed state is
 * writable by a worker. */
#define SPEC_MAX 3u
typedef struct {double s[12];uint64_t samples;uint32_t rolling,pop;} PlanRoot;
typedef struct {Layer pp[2];uint8_t order[65][64];} PlanScratch;
typedef struct {uint64_t bits,branches;int code;unsigned depth,np;uint32_t pred[SPEC_MAX];} PlanResult;
/* Cursor and scratch are private until a release/acquire DONE handoff. */
#define PLAN_YIELD (-3)
#define PLAN_CANCEL (-4)
#define PLAN_CONTINUE 0u
#define PLAN_REQUEST_YIELD 1u
#define PLAN_REQUEST_CANCEL 2u
#ifndef PLAN_CHECKPOINT
#define PLAN_CHECKPOINT 8u
#endif
_Static_assert(PLAN_CHECKPOINT>0 && 64%PLAN_CHECKPOINT==0,"checkpoint must divide horizon");
typedef struct {unsigned depth,m,ix;uint64_t branches;} PlanCursor;
typedef PlanResult (*PlanFn)(const PlanRoot *,const double *,PlanScratch *,unsigned,PlanCursor *,const _Atomic unsigned *);
static inline PlanRoot root_from(const BeamState *s){PlanRoot r;memcpy(r.s,s->s,sizeof r.s);r.samples=s->samples;r.rolling=s->rolling;r.pop=s->pop;return r;}
static inline int same_root(const PlanRoot *a,const PlanRoot *b){return a->samples==b->samples&&a->rolling==b->rolling&&a->pop==b->pop&&!memcmp(a->s,b->s,sizeof a->s);}
/* Trace only the upper 32 bits of an alternate path. At depth 32 the
 * physical retained rank identifies a unique prefix in this tree. Thus
 * equal midpoint rank is an exact prefix match, without retracing it.
 * The keys only determine a heuristic order; none is an authority. */
static inline uint32_t suffix(const uint8_t order[65][64],unsigned id,unsigned *mid){
 uint32_t bits=(uint32_t)(id>>5)<<31;unsigned rank=id&31;
 for(unsigned j=63;j>32;j--){id=order[j][rank];bits|=(uint32_t)(id>>5)<<(j-33);rank=id&31;}
 *mid=rank;return bits;
}
static __attribute__((noinline)) unsigned predict_more(const Selection *last,unsigned nb,const uint8_t order[65][64],unsigned winner,unsigned mid,unsigned want,uint32_t pred[SPEC_MAX]){
 Keys keys[4];for(unsigned k=0;k<4;k++)keys[k]=k<nb?last->blocks[k]:empty_keys();
 unsigned n=1;
 /* Bounded search: at most 12 coarse candidates, skipping the winner
  * and any path with a different first half. Predictor failures cost
  * performance only; they never authorize a state transition. */
 for(unsigned scan=0;scan<12&&n<want;scan++){
  Keys v=_mm512_min_epu32(_mm512_min_epu32(keys[0],keys[1]),_mm512_min_epu32(keys[2],keys[3]));uint32_t key=_mm512_reduce_min_epu32(v);
  if(key==UINT32_MAX)break;
  Keys kv=_mm512_set1_epi32((int)key);for(unsigned k=0;k<4;k++)keys[k]=_mm512_mask_mov_epi32(keys[k],_mm512_cmpeq_epi32_mask(keys[k],kv),empty_keys());
  unsigned id=key&63;if(id==winner)continue;unsigned m;uint32_t b=suffix(order,id,&m);if(m!=mid)continue;
  unsigned unique=1;for(unsigned k=0;k<n;k++)if(b==pred[k])unique=0;if(unique)pred[n++]=b;
 }
 return n;
}
static inline __attribute__((always_inline)) PlanResult plan(const BeamConfig *p,const Surrogate *sur,const PlanRoot *s,const double *in,PlanScratch *scratch,unsigned want,PlanCursor *cursor,const _Atomic unsigned *request){
 PlanResult result={0};Layer *pp=scratch->pp;uint8_t (*order)[64]=scratch->order;
 Selection last;unsigned lastnb=0;
  unsigned len=p->h,m=1,ix=0;int retry=0;
  if(cursor->depth){m=cursor->m;ix=cursor->ix;result.branches=cursor->branches;}
  else {
   Layer *root=&pp[0];root->s0[0]=s->s[0];root->cost[0]=root->cost[32]=0.;root->population[0]=pack_root_population(s->rolling,s->pop);for(unsigned k=1;k<12;k++)root->upper[k-1][0]=s->s[k];order[0][0]=(uint8_t)((s->rolling&1u)*32u);
   for(unsigned k=0;k<12;k++)if(fabs(s->s[k])>state_bounds[k])retry=1;
  }
  unsigned skip_guard=0;
  for(unsigned j=cursor->depth;j<len&&!retry;j++){
   unsigned probe_ok=1,guard_mode=(j&3u)==0?1u:skip_guard?2u:0u;
   Selection sel;sel.n=0;unsigned nb=1;while(nb<(m+7)/8)nb*=2;if(nb==4&&m<=24)sel.blocks[3]=empty_keys();double x=in[j];
   if(m<=16&&j+1<len){for(unsigned i=0;i<m;i+=LANES){unsigned n=m-i<LANES?m-i:LANES;if(!group(p,sur,&pp[ix],order[j],i,n,x,s->samples+j,j,0,&pp[1-ix],&sel,guard_mode,&probe_ok)){retry=1;break;}}}
   else {for(unsigned i=0;i<m;i+=LANES){unsigned n=m-i<LANES?m-i:LANES;if(!group(p,sur,&pp[ix],order[j],i,n,x,s->samples+j,j,1,&pp[1-ix],&sel,guard_mode,&probe_ok)){retry=1;break;}}}
   if((j&3u)==0)skip_guard=probe_ok;
   if(retry)break;
   result.branches+=sel.n;ix=1-ix;m=sel.n<p->w?sel.n:p->w;if(!m){result.code=BEAM_EXHAUSTION;result.depth=j;return result;}
   unsigned ambiguity_bins=sur->bins+EXTRA_BINS;if(j+1==len){if(!select_final(p,&pp[ix],&sel,nb,ambiguity_bins,order[j+1]))retry=2;else if(want>1){last=sel;lastnb=nb;}}else if(!partition(p,&pp[ix],&sel,nb,ambiguity_bins,order[j+1]))retry=2;
   if(!retry&&request&&j+1<len&&(j+1)%PLAN_CHECKPOINT==0){
    unsigned action=atomic_load_explicit(request,memory_order_acquire);
    if(action!=PLAN_CONTINUE){
     if(action==PLAN_REQUEST_YIELD){*cursor=(PlanCursor){j+1,m,ix,result.branches};result.code=PLAN_YIELD;}
     else result.code=PLAN_CANCEL;
     return result;
    }
   }
  }
 if(retry){result.code=-retry;return result;}
 unsigned winner=order[len][0],mid=0;uint64_t bits=0;unsigned rank=0;
 for(unsigned j=len;j>0;j--){unsigned id=order[j][rank];bits|=(uint64_t)(id>>5)<<(j-1);rank=id&31;if(j==33)mid=rank;}
 result.bits=bits;
 if(want){result.pred[0]=(uint32_t)(bits>>32);result.np=1;if(want>1&&lastnb)result.np=predict_more(&last,lastnb,order,winner,mid,want,result.pred);}
 return result;
}
static PlanResult plan0(const PlanRoot *s,const double *in,PlanScratch *scratch,unsigned want,PlanCursor *cursor,const _Atomic unsigned *request){return plan(&frozen_configs[0],&surrogates[0],s,in,scratch,want,cursor,request);}
static PlanResult plan1(const PlanRoot *s,const double *in,PlanScratch *scratch,unsigned want,PlanCursor *cursor,const _Atomic unsigned *request){return plan(&frozen_configs[1],&surrogates[1],s,in,scratch,want,cursor,request);}
/* Exactly the R8 commit loop; retries never publish speculative counts. */
static inline int commit_result(const BeamConfig *p,BeamState *s,const double *in,size_t commit,int8_t *out,size_t *done,PlanResult result){
 size_t n=p->stride;if(n>commit-*done)n=commit-*done;
 if(result.code==PLAN_YIELD||result.code==PLAN_CANCEL){s->status=BEAM_INVARIANT;return s->status;}
 if(result.code<0){size_t advanced=0;int rc=beam12_rank4_process(p,s,in+*done,n+p->h-1,n,out+*done,&advanced);*done+=advanced;return rc;}
 s->plans++;s->branches+=result.branches;
 if(result.code){s->status=result.code;s->failed_depth=result.depth;return result.code;}
 uint64_t bits=result.bits;
  return commit_bits(p,s,in,out,done,n,bits);
}
extern int beam12_r9_gather_process(const BeamConfig *,BeamState *,const double *,size_t,size_t,int8_t *,size_t *);
#include "spec_scheduler.h"
static int match(const BeamConfig *p,const BeamConfig *c){
 return p&&p->h==c->h&&p->w==c->w&&p->stride==c->stride&&p->pn==c->pn&&p->lambda==c->lambda&&p->elimit==c->elimit&&
 !memcmp(p->a,c->a,sizeof(c->a))&&!memcmp(p->d,c->d,sizeof(c->d))&&!memcmp(p->c,c->c,sizeof(c->c))&&!memcmp(p->k,c->k,sizeof(c->k))&&!memcmp(p->proj,c->proj,15*12*sizeof(double));
}
/* High-ISA entry is hidden and called only after baseline dispatch. */
extern int beam12_r9_gather_process(const BeamConfig *,BeamState *,const double *,size_t,size_t,int8_t *,size_t *);
int beam12_plan_process(const BeamConfig *p,BeamState *s,const double *in,size_t available,size_t commit,int8_t *out,size_t *done,unsigned workers){
 unsigned ci;if(match(p,&frozen_configs[0]))ci=0;else if(match(p,&frozen_configs[1]))ci=1;else return beam12_r9_gather_process(p,s,in,available,commit,out,done);
 if(!workers||commit<SPEC_MIN_COMMIT)return beam12_r9_gather_process(p,s,in,available,commit,out,done);
 int rc=admission(p,s,in,available,commit,out,done);if(rc)return rc;
 return speculative_frozen(&frozen_configs[ci],ci?plan1:plan0,s,in,available,commit,out,done,workers);
}
#ifdef BEAM9_TEST
int beam12_plan_serial_test(const BeamConfig *p,BeamState *s,const double *in,size_t available,size_t commit,int8_t *out,size_t *done){
 unsigned ci;if(match(p,&frozen_configs[0]))ci=0;else if(match(p,&frozen_configs[1]))ci=1;else return beam12_r9_gather_process(p,s,in,available,commit,out,done);
 int rc=admission(p,s,in,available,commit,out,done);if(rc)return rc;
 PlanScratch scratch={0};PlanFn fn=ci?plan1:plan0;
 while(*done<commit){PlanRoot r=root_from(s);PlanCursor cursor={0};PlanResult result=fn(&r,in+*done,&scratch,0,&cursor,NULL);rc=commit_result(&frozen_configs[ci],s,in,commit,out,done,result);if(rc)return rc;}return 0;
}
#endif
