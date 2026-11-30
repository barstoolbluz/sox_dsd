/* Population-aware receding-horizon quantizer. Derived conceptually from
 * supplied DSD128 beam_stream64.c; always predictive, never a recovery mode. */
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
/* State planes indexed by previous parent rank; children occupy
 * physical slots rank and rank+64, sharing all eleven upper states.
 * Population stores rolling in bits 0..27 and count in bits 32..63. */
typedef struct {
 double upper[11][64], s0[128], cost[128], score[128];
 uint64_t population[128];
} Layer;
static inline unsigned physical(unsigned ordinal){return (ordinal>>1)+64*(ordinal&1u);}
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
static inline int next(const BeamConfig *p,const double *s,double x,int q,double *t){
 t[0]=p->d[0]*s[0]-p->k[0]*s[1];t[0]=t[0]+x;t[0]=t[0]-(double)q;
 for(int i=1;i<11;i++){double b=p->d[i]*s[i]+p->c[i]*s[i-1];t[i]=b-p->k[i]*s[i+1];}t[11]=p->d[11]*s[11]+p->c[11]*s[10];
 if(!(fabs(t[0])<=6.))return 0;
 for(int i=1;i<12;i++)if(!isfinite(t[i]))return 0;
 return 1;
}
#include <immintrin.h>
#include "qr_tables.h"
/* Positive finite binary64 values are ordered by their unsigned word.
 * Reserve seven low bits for the stable original ordinal (0..127).
 * Sorting these bucket keys is exact between buckets; within each
 * bucket, restore full score order and original ordinal before selection. */
#define ORD_MASK UINT64_C(127)
typedef __m512i Keys;
typedef struct {Keys blocks[16];unsigned n;} Selection;
static inline Keys empty_keys(void){return _mm512_set1_epi64(-1);}
static inline Keys stage(Keys a,__m512i i,__mmask8 high){Keys b=_mm512_permutexvar_epi64(i,a);return _mm512_mask_max_epu64(_mm512_min_epu64(a,b),high,a,b);}
static inline Keys merge8(Keys a){
 a=stage(a,_mm512_setr_epi64(4,5,6,7,0,1,2,3),0xf0);
 a=stage(a,_mm512_setr_epi64(2,3,0,1,6,7,4,5),0xcc);
 return stage(a,_mm512_setr_epi64(1,0,3,2,5,4,7,6),0xaa);
}
static inline Keys sort8(Keys a){
 a=stage(a,_mm512_setr_epi64(1,0,3,2,5,4,7,6),0x66);
 a=stage(a,_mm512_setr_epi64(2,3,0,1,6,7,4,5),0x3c);
 a=stage(a,_mm512_setr_epi64(1,0,3,2,5,4,7,6),0x5a);
 return merge8(a);
}
static inline Keys reverse(Keys a){return _mm512_permutexvar_epi64(_mm512_setr_epi64(7,6,5,4,3,2,1,0),a);}
static inline void sort_layer_generic(Selection *d,unsigned nblocks){
 for(unsigned i=0;i<nblocks;i++){d->blocks[i]=sort8(d->blocks[i]);if(i&1)d->blocks[i]=reverse(d->blocks[i]);}
 for(unsigned k=2;k<=nblocks;k*=2){
  for(unsigned j=k/2;j;j/=2)for(unsigned i=0;i<nblocks;i++)if(!(i&j)){
   unsigned q=i|j;Keys a=d->blocks[i],b=d->blocks[q],lo=_mm512_min_epu64(a,b),hi=_mm512_max_epu64(a,b);
   if(i&k){d->blocks[i]=hi;d->blocks[q]=lo;}else{d->blocks[i]=lo;d->blocks[q]=hi;}
  }
  for(unsigned i=0;i<nblocks;i++){Keys a=d->blocks[i];d->blocks[i]=(i&k)?reverse(merge8(reverse(a))):merge8(a);}
 }
}
/* Constant eight-block bitonic network for the common width-32 case.
 * The generic network handles all other widths. */
static inline void sort_layer(Selection *d,unsigned nblocks){
 if(nblocks!=8){sort_layer_generic(d,nblocks);return;}
 Keys v0=sort8(d->blocks[0]);
 Keys v1=reverse(sort8(d->blocks[1]));
 Keys v2=sort8(d->blocks[2]);
 Keys v3=reverse(sort8(d->blocks[3]));
 Keys v4=sort8(d->blocks[4]);
 Keys v5=reverse(sort8(d->blocks[5]));
 Keys v6=sort8(d->blocks[6]);
 Keys v7=reverse(sort8(d->blocks[7]));
 {Keys lo=_mm512_min_epu64(v0,v1),hi=_mm512_max_epu64(v0,v1);v0=lo;v1=hi;}
 {Keys lo=_mm512_min_epu64(v2,v3),hi=_mm512_max_epu64(v2,v3);v2=hi;v3=lo;}
 {Keys lo=_mm512_min_epu64(v4,v5),hi=_mm512_max_epu64(v4,v5);v4=lo;v5=hi;}
 {Keys lo=_mm512_min_epu64(v6,v7),hi=_mm512_max_epu64(v6,v7);v6=hi;v7=lo;}
 v0=merge8(v0);
 v1=merge8(v1);
 v2=reverse(merge8(reverse(v2)));
 v3=reverse(merge8(reverse(v3)));
 v4=merge8(v4);
 v5=merge8(v5);
 v6=reverse(merge8(reverse(v6)));
 v7=reverse(merge8(reverse(v7)));
 {Keys lo=_mm512_min_epu64(v0,v2),hi=_mm512_max_epu64(v0,v2);v0=lo;v2=hi;}
 {Keys lo=_mm512_min_epu64(v1,v3),hi=_mm512_max_epu64(v1,v3);v1=lo;v3=hi;}
 {Keys lo=_mm512_min_epu64(v4,v6),hi=_mm512_max_epu64(v4,v6);v4=hi;v6=lo;}
 {Keys lo=_mm512_min_epu64(v5,v7),hi=_mm512_max_epu64(v5,v7);v5=hi;v7=lo;}
 {Keys lo=_mm512_min_epu64(v0,v1),hi=_mm512_max_epu64(v0,v1);v0=lo;v1=hi;}
 {Keys lo=_mm512_min_epu64(v2,v3),hi=_mm512_max_epu64(v2,v3);v2=lo;v3=hi;}
 {Keys lo=_mm512_min_epu64(v4,v5),hi=_mm512_max_epu64(v4,v5);v4=hi;v5=lo;}
 {Keys lo=_mm512_min_epu64(v6,v7),hi=_mm512_max_epu64(v6,v7);v6=hi;v7=lo;}
 v0=merge8(v0);
 v1=merge8(v1);
 v2=merge8(v2);
 v3=merge8(v3);
 v4=reverse(merge8(reverse(v4)));
 v5=reverse(merge8(reverse(v5)));
 v6=reverse(merge8(reverse(v6)));
 v7=reverse(merge8(reverse(v7)));
 {Keys lo=_mm512_min_epu64(v0,v4),hi=_mm512_max_epu64(v0,v4);v0=lo;v4=hi;}
 {Keys lo=_mm512_min_epu64(v1,v5),hi=_mm512_max_epu64(v1,v5);v1=lo;v5=hi;}
 {Keys lo=_mm512_min_epu64(v2,v6),hi=_mm512_max_epu64(v2,v6);v2=lo;v6=hi;}
 {Keys lo=_mm512_min_epu64(v3,v7),hi=_mm512_max_epu64(v3,v7);v3=lo;v7=hi;}
 {Keys lo=_mm512_min_epu64(v0,v2),hi=_mm512_max_epu64(v0,v2);v0=lo;v2=hi;}
 {Keys lo=_mm512_min_epu64(v1,v3),hi=_mm512_max_epu64(v1,v3);v1=lo;v3=hi;}
 {Keys lo=_mm512_min_epu64(v4,v6),hi=_mm512_max_epu64(v4,v6);v4=lo;v6=hi;}
 {Keys lo=_mm512_min_epu64(v5,v7),hi=_mm512_max_epu64(v5,v7);v5=lo;v7=hi;}
 {Keys lo=_mm512_min_epu64(v0,v1),hi=_mm512_max_epu64(v0,v1);v0=lo;v1=hi;}
 {Keys lo=_mm512_min_epu64(v2,v3),hi=_mm512_max_epu64(v2,v3);v2=lo;v3=hi;}
 {Keys lo=_mm512_min_epu64(v4,v5),hi=_mm512_max_epu64(v4,v5);v4=lo;v5=hi;}
 {Keys lo=_mm512_min_epu64(v6,v7),hi=_mm512_max_epu64(v6,v7);v6=lo;v7=hi;}
 v0=merge8(v0);
 v1=merge8(v1);
 v2=merge8(v2);
 v3=merge8(v3);
 v4=merge8(v4);
 v5=merge8(v5);
 v6=merge8(v6);
 v7=merge8(v7);
 d->blocks[0]=v0;
 d->blocks[1]=v1;
 d->blocks[2]=v2;
 d->blocks[3]=v3;
 d->blocks[4]=v4;
 d->blocks[5]=v5;
 d->blocks[6]=v6;
 d->blocks[7]=v7;
}
static inline double exact_score(const BeamConfig *p,const Layer *d,unsigned id){
 double sum=0.;unsigned idx=id&63;
 for(unsigned r=0;r<p->pn;r++){
  double v=0.+p->proj[r][0]*d->s0[id];
  for(unsigned k=1;k<12;k++)v=v+p->proj[r][k]*d->upper[k-1][idx];
  sum=sum+v*v;
 }
 return d->cost[id]+p->lambda*sum;
}
static inline void resolve(const BeamConfig *p,const Surrogate *sur,const Layer *paths,const Selection *sel,unsigned count,unsigned keep,uint8_t *order){
 uint64_t keys[136]={0};
 for(unsigned k=0;k<(count+7)/8;k++)_mm512_storeu_si512(keys+k*8,sel->blocks[k]);
 /* In the common no-collision case, convert the retained ordinals to
    physical slots in batches. A bit in ambiguity marks an adjacent pair
    whose score intervals overlap or are too close to certify. */
 uint64_t ambiguity[2]={0,0};
 const __m512i mask=_mm512_set1_epi64(ORD_MASK),notmask=_mm512_set1_epi64(~ORD_MASK);
 for(unsigned k=0;k<(keep+7)/8;k++){
  __m512i v=sel->blocks[k],ord=_mm512_and_si512(v,mask);
  __m512i physical_ids=_mm512_or_si512(_mm512_srli_epi64(ord,1),_mm512_slli_epi64(_mm512_and_si512(ord,_mm512_set1_epi64(1)),6));
  _mm_storel_epi64((__m128i*)(void*)(order+k*8),_mm512_cvtepi64_epi8(physical_ids));
 }
 for(unsigned k=0;k<(count-1+7)/8;k++){
  __m512i prev=sel->blocks[k],next=_mm512_loadu_si512(keys+k*8+1);
  unsigned n=count-1-k*8;if(n>8)n=8;
  unsigned near;
  if(sur){
   __m512d hi=_mm512_castsi512_pd(_mm512_or_si512(prev,mask)),lo=_mm512_castsi512_pd(_mm512_and_si512(next,notmask));
   near=_mm512_mask_cmp_pd_mask((1u<<n)-1u,_mm512_maskz_sub_pd((1u<<n)-1u,lo,hi),_mm512_set1_pd(4*sur->err),_CMP_LE_OQ);
  }else near=_mm512_cmpeq_epi64_mask(_mm512_and_si512(prev,notmask),_mm512_and_si512(next,notmask));
  ambiguity[k/8]|=(uint64_t)(near&((1u<<n)-1u))<<(8*(k%8));
 }
 /* Locate only ambiguous runs. Their last candidate may be past keep.
    Recompute exact scores in the triangular mode; exact mode already
    stores them. Stable original ordinal breaks equal-score ties. */
 for(unsigned i=0;i<keep;){
  unsigned half=i/64,off=i%64;
  uint64_t remaining=ambiguity[half]>>off;
  if(!remaining){i=64*(half+1);continue;}
  i+=(unsigned)__builtin_ctzll(remaining);if(i>=keep)break;
  unsigned j=i+1;
  while(j<count&&((ambiguity[(j-1)/64]>>((j-1)%64))&1u))j++;
  double exact[128];
  for(unsigned k=i;k<j;k++)exact[k]=sur?exact_score(p,paths,physical(keys[k]&ORD_MASK)):paths->score[physical(keys[k]&ORD_MASK)];
  for(unsigned k=i+1;k<j;k++){
   unsigned l=k;uint64_t v=keys[k];double score=exact[k];
   while(l>i&&(score<exact[l-1]||(score==exact[l-1]&&(v&ORD_MASK)<(keys[l-1]&ORD_MASK)))){keys[l]=keys[l-1];exact[l]=exact[l-1];l--;}
   keys[l]=v;exact[l]=score;
  }
  for(unsigned k=i;k<j&&k<keep;k++)order[k]=physical(keys[k]&ORD_MASK);
  i=j;
 }
}
static inline int population(uint32_t rolling,uint32_t pop,int q,uint64_t sample,uint32_t *r,uint32_t *p){*p=pop-((rolling>>27)&1u)+(q>0);*r=((rolling<<1)|(q>0))&0xfffffffu;return sample<27||(*p>=4&&*p<=24);}

#define LANES 8
typedef __m512d Vec;
typedef __m512i Int;
static inline Vec splat(double x){return _mm512_set1_pd(x);}
static inline Int isplat(uint64_t x){return _mm512_set1_epi64((long long)x);}
static inline Vec absvec(Vec x){return _mm512_andnot_pd(splat(-0.),x);}
static inline Vec plus(Vec a,Vec b){return _mm512_add_pd(a,b);}
static inline Vec minus(Vec a,Vec b){return _mm512_sub_pd(a,b);}
static inline Vec mul(Vec a,Vec b){return _mm512_mul_pd(a,b);}
static inline Int gatheri(const uint64_t *a,Int ids,unsigned active){return _mm512_mask_i64gather_epi64(isplat(0),active,ids,a,8);}
static inline Vec gather(const double *a,Int ids,unsigned active){return _mm512_mask_i64gather_pd(splat(0),active,ids,a,8);}
static inline Vec gather_upper32(const double *a,Int idx){
 Vec lo=_mm512_permutex2var_pd(_mm512_loadu_pd(a),idx,_mm512_loadu_pd(a+8));
 Vec hi=_mm512_permutex2var_pd(_mm512_loadu_pd(a+16),idx,_mm512_loadu_pd(a+24));
 return _mm512_mask_blend_pd(_mm512_test_epi64_mask(idx,isplat(16)),lo,hi);
}
static inline Vec gather_child32(const double *a,Int ids){
 Vec lo=gather_upper32(a,ids),hi=gather_upper32(a+64,ids);
 return _mm512_mask_blend_pd(_mm512_test_epi64_mask(ids,isplat(64)),lo,hi);
}
static inline Int gather_childi32(const uint64_t *a,Int ids){
 Int lo0=_mm512_permutex2var_epi64(_mm512_loadu_si512(a),ids,_mm512_loadu_si512(a+8));
 Int lo1=_mm512_permutex2var_epi64(_mm512_loadu_si512(a+16),ids,_mm512_loadu_si512(a+24));
 Int hi0=_mm512_permutex2var_epi64(_mm512_loadu_si512(a+64),ids,_mm512_loadu_si512(a+72));
 Int hi1=_mm512_permutex2var_epi64(_mm512_loadu_si512(a+80),ids,_mm512_loadu_si512(a+88));
 unsigned m=_mm512_test_epi64_mask(ids,isplat(16));
 return _mm512_mask_blend_epi64(_mm512_test_epi64_mask(ids,isplat(64)),_mm512_mask_blend_epi64(m,lo0,lo1),_mm512_mask_blend_epi64(m,hi0,hi1));
}
/* The certified surrogate is used only for ordering. Every recurrence,
 * error/population admission, accumulated cost and exact tie recomputation
 * remains in the original binary64 arithmetic. Explicit FMA is permitted
 * only inside this helper; its error certificate allows either operation
 * graph. Only the first row depends on the child's first state. */
static inline void triangular_scores(const Surrogate *sur,const Vec t[12],Vec tm,Vec tp,Vec cm,Vec cp,double lambda,Vec *sm,Vec *sp){
 const Vec zero=splat(0.);
  const double (*r)[12]=sur->r;
  /* R is upper triangular: only row zero depends on s0. The other
     eleven rows' squared contributions are shared by both children. */
  Vec shared=zero;
#define ROW(I) do{Vec z=mul(splat(r[I][I]),t[I]);for(unsigned k=I+1;k<12;k++)z=_mm512_fmadd_pd(splat(r[I][k]),t[k],z);shared=_mm512_fmadd_pd(z,z,shared);}while(0)
  ROW(1);ROW(2);ROW(3);ROW(4);ROW(5);ROW(6);ROW(7);ROW(8);ROW(9);ROW(10);ROW(11);
#undef ROW
  Vec upper=mul(splat(r[0][1]),t[1]);
  for(unsigned k=2;k<12;k++)upper=_mm512_fmadd_pd(splat(r[0][k]),t[k],upper);
  Vec am=_mm512_fmadd_pd(splat(r[0][0]),tm,upper),ap=_mm512_fmadd_pd(splat(r[0][0]),tp,upper);
  *sm=plus(cm,mul(splat(lambda),_mm512_fmadd_pd(am,am,shared)));*sp=plus(cp,mul(splat(lambda),_mm512_fmadd_pd(ap,ap,shared)));
}
static inline void group(const BeamConfig *p,const Surrogate *sur,const Layer *parents,const uint8_t *order,unsigned i,unsigned n,double x,uint64_t sample,Layer *dest,Selection *sel,BeamState *st){
 unsigned active=(1u<<n)-1u;
 Int ids=_mm512_cvtepu8_epi64(_mm_loadl_epi64((const __m128i*)(const void*)(order+i))),idx=_mm512_and_si512(ids,isplat(63));
 Vec a[12],t[12],v=splat(x),zero=splat(0.);
 a[0]=p->w<=32?gather_child32(parents->s0,ids):gather(parents->s0,ids,active);
 if(p->w<=32)for(unsigned k=1;k<12;k++)a[k]=gather_upper32(parents->upper[k-1],idx);
 else for(unsigned k=1;k<12;k++)a[k]=gather(parents->upper[k-1],idx,active);
 for(unsigned k=0;k<12;k++)v=plus(v,mul(splat(p->a[k]),a[k]));
 t[0]=plus(minus(mul(splat(p->d[0]),a[0]),mul(splat(p->k[0]),a[1])),splat(x));
 for(unsigned k=1;k<11;k++)t[k]=minus(plus(mul(splat(p->d[k]),a[k]),mul(splat(p->c[k]),a[k-1])),mul(splat(p->k[k]),a[k+1]));
 t[11]=plus(mul(splat(p->d[11]),a[11]),mul(splat(p->c[11]),a[10]));
 Vec tm=minus(t[0],splat(-1.)),tp=minus(t[0],splat(1.));
 Vec em=absvec(minus(splat(-1.),v)),ep=absvec(minus(splat(1.),v));
 unsigned domain=active;
 if(sur)for(unsigned k=1;k<12;k++)domain&=_mm512_cmp_pd_mask(absvec(t[k]),splat(state_bounds[k]),_CMP_LE_OQ);
 unsigned finite=_mm512_cmp_pd_mask(absvec(v),splat(DBL_MAX),_CMP_LE_OQ);
 if(!sur||domain!=active)for(unsigned k=1;k<12;k++)finite&=_mm512_cmp_pd_mask(absvec(t[k]),splat(DBL_MAX),_CMP_LE_OQ);
 unsigned okm=active&finite&_mm512_cmp_pd_mask(em,splat(p->elimit),_CMP_LE_OQ)&_mm512_cmp_pd_mask(absvec(tm),splat(6.),_CMP_LE_OQ);
 unsigned okp=active&finite&_mm512_cmp_pd_mask(ep,splat(p->elimit),_CMP_LE_OQ)&_mm512_cmp_pd_mask(absvec(tp),splat(6.),_CMP_LE_OQ);
 Int packed=p->w<=32?gather_childi32(parents->population,ids):gatheri(parents->population,ids,active),rolls=_mm512_and_si512(packed,isplat(0xfffffffu)),pops=_mm512_srli_epi64(packed,32);
 Int pm=_mm512_sub_epi64(pops,_mm512_srli_epi64(rolls,27)),pp=_mm512_add_epi64(pm,isplat(1));
 Int rm=_mm512_and_si512(_mm512_slli_epi64(rolls,1),isplat(0xfffffffu)),rp=_mm512_or_si512(rm,isplat(1));
 if(sample>=27){okm&=_mm512_cmp_epu64_mask(pm,isplat(4),_MM_CMPINT_GE)&_mm512_cmp_epu64_mask(pm,isplat(24),_MM_CMPINT_LE);okp&=_mm512_cmp_epu64_mask(pp,isplat(4),_MM_CMPINT_GE)&_mm512_cmp_epu64_mask(pp,isplat(24),_MM_CMPINT_LE);}
 st->branches+=(unsigned)__builtin_popcount(okm)+(unsigned)__builtin_popcount(okp);
 if(!(okm|okp))return;
 for(unsigned k=1;k<12;k++)_mm512_storeu_pd(dest->upper[k-1]+i,t[k]);
 Vec oldcost=p->w<=32?gather_child32(parents->cost,ids):gather(parents->cost,ids,active);
 Vec om=_mm512_max_pd(minus(em,splat(1.)),zero),op=_mm512_max_pd(minus(ep,splat(1.)),zero);
 Vec cm=plus(plus(oldcost,mul(em,em)),mul(mul(splat(4.),om),om));
 Vec cp=plus(plus(oldcost,mul(ep,ep)),mul(mul(splat(4.),op),op));
 Vec sm,sp;
 if(sur&&((okm|okp)&~domain)==0&&!(okm&~_mm512_cmp_pd_mask(cm,splat(1024.),_CMP_LE_OQ))&&!(okp&~_mm512_cmp_pd_mask(cp,splat(1024.),_CMP_LE_OQ))){
  triangular_scores(sur,t,tm,tp,cm,cp,p->lambda,&sm,&sp);
 }else{
 Vec vm=zero,vp=zero;
 for(unsigned r=0;r<p->pn;r++){
  Vec c0=splat(p->proj[r][0]),am=plus(zero,mul(c0,tm)),ap=plus(zero,mul(c0,tp));
#define PROJ(K) do{Vec m=mul(splat(p->proj[r][K]),t[K]);am=plus(am,m);ap=plus(ap,m);}while(0)
  PROJ(1);PROJ(2);PROJ(3);PROJ(4);PROJ(5);PROJ(6);PROJ(7);PROJ(8);PROJ(9);PROJ(10);PROJ(11);
#undef PROJ
  vm=plus(vm,mul(am,am));vp=plus(vp,mul(ap,ap));
 }
 sm=plus(cm,mul(splat(p->lambda),vm));sp=plus(cp,mul(splat(p->lambda),vp));
 }
 okm&=_mm512_cmp_pd_mask(absvec(sm),splat(DBL_MAX),_CMP_LE_OQ);okp&=_mm512_cmp_pd_mask(absvec(sp),splat(DBL_MAX),_CMP_LE_OQ);
 _mm512_storeu_pd(dest->s0+i,tm);_mm512_storeu_pd(dest->s0+64+i,tp);
 _mm512_storeu_pd(dest->cost+i,cm);_mm512_storeu_pd(dest->cost+64+i,cp);
 if(!sur){_mm512_storeu_pd(dest->score+i,sm);_mm512_storeu_pd(dest->score+64+i,sp);}
 _mm512_storeu_si512((void*)(dest->population+i),_mm512_or_si512(rm,_mm512_slli_epi64(pm,32)));
 _mm512_storeu_si512((void*)(dest->population+64+i),_mm512_or_si512(rp,_mm512_slli_epi64(pp,32)));
 Int ordinal=_mm512_add_epi64(isplat(2*i),_mm512_setr_epi64(0,2,4,6,8,10,12,14));
 Int km=_mm512_or_si512(_mm512_and_si512(_mm512_castpd_si512(sm),isplat(~ORD_MASK)),ordinal);
 Int kp=_mm512_or_si512(_mm512_and_si512(_mm512_castpd_si512(sp),isplat(~ORD_MASK)),_mm512_or_si512(ordinal,isplat(1)));
 km=_mm512_mask_mov_epi64(isplat(UINT64_MAX),okm,km);kp=_mm512_mask_mov_epi64(isplat(UINT64_MAX),okp,kp);
 sel->blocks[i/4]=km;sel->blocks[i/4+1]=kp;
 sel->n+=(unsigned)__builtin_popcount(okm)+(unsigned)__builtin_popcount(okp);
}
int beam12_process(const BeamConfig *p,BeamState *s,const double *in,size_t available,size_t commit,int8_t *out,size_t *done){
 if(!cfg(p)||!s||!in||!out||!done||available>SIZE_MAX/8||commit>available||available-commit<p->h-1||commit>INT64_MAX)return BEAM_ARGUMENT;
 if(overlap(s,sizeof(*s),in,available*8)||overlap(s,sizeof(*s),out,commit)||overlap(p,sizeof(*p),s,sizeof(*s))||overlap(p,sizeof(*p),out,commit)||overlap(in,available*8,out,commit)||overlap(done,sizeof(*done),p,sizeof(*p))||overlap(done,sizeof(*done),s,sizeof(*s))||overlap(done,sizeof(*done),in,available*8)||overlap(done,sizeof(*done),out,commit))return BEAM_ARGUMENT;
 *done=0;if(!env())return BEAM_ENV;if(beam12_validate(s)||s->status||commit>(uint64_t)INT64_MAX-s->samples||s->samples+commit>(UINT64_MAX/(2*64*64)))return BEAM_STATE;
 for(size_t i=0;i<available;i++)if(!isfinite(in[i])||fabs(in[i])>.5+0x1p-28)return BEAM_INPUT;
 /* Every nonterminal caller chunk is a multiple of stride. Last partial
    chunk still plans H future samples; input producer supplies H-1 lookahead. */
 const Surrogate *sur=NULL;
 if(p->pn==15&&p->lambda==0.01)for(unsigned k=0;k<sizeof(surrogates)/sizeof(surrogates[0]);k++)if(!memcmp(p->proj,surrogates[k].p,sizeof(surrogates[k].p))){sur=&surrogates[k];break;}
 /* Zero initialization also makes full-vector permutes over unused
    slots defined. One byte per rank per depth records ancestry. */
 Layer pp[2]={0};uint8_t order[65][64]={{0}};
 while(*done<commit){
  unsigned len=p->h,m=1,ix=0;Layer *root=&pp[0];root->s0[0]=s->s[0];root->cost[0]=0.;root->population[0]=s->rolling|((uint64_t)s->pop<<32);for(unsigned k=1;k<12;k++)root->upper[k-1][0]=s->s[k];order[0][0]=0;
  s->plans++;
  for(unsigned j=0;j<len;j++){
   Selection sel;sel.n=0;unsigned nb=LANES/4;while(nb<(m+3)/4)nb*=2;for(unsigned k=0;k<nb;k++)sel.blocks[k]=empty_keys();double x=in[*done+j];
   for(unsigned i=0;i<m;i+=LANES){unsigned n=m-i<LANES?m-i:LANES;group(p,sur,&pp[ix],order[j],i,n,x,s->samples+j,&pp[1-ix],&sel,s);}
   ix=1-ix;m=sel.n<p->w?sel.n:p->w;if(!m){s->status=BEAM_EXHAUSTION;s->failed_depth=j;return s->status;}
   sort_layer(&sel,nb);resolve(p,sur,&pp[ix],&sel,sel.n,m,order[j+1]);
  }
  uint64_t bits=0;unsigned rank=0;for(unsigned j=len;j>0;j--){unsigned id=order[j][rank];bits|=(uint64_t)(id>>6)<<(j-1);rank=id&63;}size_t n=p->stride;if(n>commit-*done)n=commit-*done;
  for(size_t j=0;j<n;j++){
   double x=in[*done],v=dot(p->a,s->s,x),t[12];int q=((bits>>j)&1)?1:-1;double e=fabs(q-v);uint32_t roll,pop;
   if(!(e<=p->elimit)||!population(s->rolling,s->pop,q,s->samples,&roll,&pop)||!next(p,s->s,x,q,t)){s->status=BEAM_INVARIANT;return s->status;}
   s->emax=fmax(s->emax,e);s->qmax=fmax(s->qmax,fabs(v));s->esum+=e*e;s->changed+=(q!=(signbit(v)?-1:1));memcpy(s->s,t,sizeof(t));
   for(int i=0;i<12;i++)s->maxabs[i]=fmax(s->maxabs[i],fabs(t[i]));
   s->s0min=fmin(s->s0min,t[0]);s->s0max=fmax(s->s0max,t[0]);s->rolling=roll;s->pop=pop;s->sum+=q;s->run=q==s->old?s->run+1:1;s->old=q;if(s->run>s->maxrun)s->maxrun=s->run;s->samples++;out[*done]=(int8_t)q;(*done)++;
  }
 }
 return 0;
}
