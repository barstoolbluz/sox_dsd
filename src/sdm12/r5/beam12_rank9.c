/* Frozen DSD64 predictive controller fast path. The original R4 ordered
 * kernel handles all other configurations and any uncertified plan. */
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
 * negative child's packed population. Reconstruct the positive child's
 * rolling word and count by adding 1 to each; the root stores actual state. */
typedef struct {
 double upper[11][32], s0[32], cost[64];
 uint64_t population[32];
} Layer;
static inline unsigned physical(unsigned ordinal){return (ordinal>>1)+32*(ordinal&1u);}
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
#include "rank_tables.h"
#include "frozen.h"
/* The guarded surrogate score is in [0,255). The upper 26 bits encode
 * floor(score * 2^18); the low six bits encode original branch ordinal.
 * Connected overlapping score intervals are resolved with exact scores. */
#define ORD_MASK UINT32_C(63)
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
static inline unsigned sort_layer(Selection *d,unsigned nb,unsigned ambiguity_bins){
 Keys v0=sort16(d->blocks[0]);
 if(nb==1){d->blocks[0]=v0;return d->n;}
 Keys v1=reverse16(sort16(d->blocks[1]));
 Keys lo=_mm512_min_epu32(v0,v1),hi=_mm512_max_epu32(v0,v1);
 v0=merge16(lo);v1=merge16(hi);
 if(nb==2){d->blocks[0]=v0;d->blocks[1]=v1;return d->n;}
 Keys v2=sort16(d->blocks[2]),v3=reverse16(sort16(d->blocks[3]));
 lo=_mm512_min_epu32(v2,v3);hi=_mm512_max_epu32(v2,v3);
 v2=reverse16(merge16(lo));v3=reverse16(merge16(hi));
 Keys tmp=v2;v2=v3;v3=tmp;
 lo=_mm512_min_epu32(v0,v2);hi=_mm512_max_epu32(v0,v2);v0=lo;v2=hi;
 lo=_mm512_min_epu32(v1,v3);hi=_mm512_max_epu32(v1,v3);v1=lo;v3=hi;
 lo=_mm512_min_epu32(v0,v1);hi=_mm512_max_epu32(v0,v1);v0=lo;v1=hi;
 lo=_mm512_min_epu32(v2,v3);hi=_mm512_max_epu32(v2,v3);v2=lo;v3=hi;
 d->blocks[0]=merge16(v0);d->blocks[1]=merge16(v1);
 if(d->n<=32)return d->n;
 /* v2/v3 contain the discarded half. Skip their final merge only if
  * the certified interval gap excludes every omitted candidate. */
 uint32_t high_key=_mm512_reduce_min_epu32(_mm512_min_epu32(v2,v3)),low=_mm512_reduce_max_epu32(d->blocks[1]);
 if((high_key>>6)-(low>>6)>ambiguity_bins)return 32;
 d->blocks[2]=merge16(v2);d->blocks[3]=merge16(v3);return d->n;
}
static inline double exact_score(const BeamConfig *p,const Layer *d,unsigned id){
 double sum=0.;unsigned idx=id&31;
 for(unsigned r=0;r<p->pn;r++){
  double v=0.+p->proj[r][0]*(d->s0[idx]-(id&32?1.:-1.));
  for(unsigned k=1;k<12;k++)v=v+p->proj[r][k]*d->upper[k-1][idx];
  sum=sum+v*v;
 }
 return d->cost[id]+p->lambda*sum;
}
static inline void resolve(const BeamConfig *p,const Layer *paths,const Selection *sel,unsigned count,unsigned keep,uint8_t *order,unsigned ambiguity_bins){
 uint32_t keys[80]={0};uint64_t ambiguity=0;
 for(unsigned k=0;k<(count+15)/16;k++)_mm512_storeu_si512(keys+k*16,sel->blocks[k]);
 for(unsigned k=0;k<(keep+15)/16;k++){
  Keys ord=_mm512_and_si512(sel->blocks[k],_mm512_set1_epi32(63));
  Keys ids=_mm512_or_si512(_mm512_srli_epi32(ord,1),_mm512_slli_epi32(_mm512_and_si512(ord,_mm512_set1_epi32(1)),5));
  _mm_storeu_si128((__m128i*)(void*)(order+k*16),_mm512_cvtepi32_epi8(ids));
 }
 for(unsigned k=0;k<(count-1+15)/16;k++){
  Keys next=_mm512_loadu_si512(keys+k*16+1);
  unsigned n=count-1-k*16;if(n>16)n=16;
  unsigned near=_mm512_cmp_epu32_mask(_mm512_sub_epi32(_mm512_srli_epi32(next,6),_mm512_srli_epi32(sel->blocks[k],6)),_mm512_set1_epi32(ambiguity_bins),_MM_CMPINT_LE);
  ambiguity|=(uint64_t)(near&((1u<<n)-1u))<<(k*16);
 }
 for(unsigned i=0;i<keep;){
  uint64_t remaining=ambiguity>>i;if(!remaining)break;
  i+=(unsigned)__builtin_ctzll(remaining);if(i>=keep)break;
  unsigned j=i+1;while(j<count&&((ambiguity>>(j-1))&1u))j++;
  double exact[64];
  for(unsigned k=i;k<j;k++)exact[k]=exact_score(p,paths,physical(keys[k]&ORD_MASK));
  for(unsigned k=i+1;k<j;k++){unsigned l=k;uint32_t key=keys[k];double score=exact[k];while(l>i&&(score<exact[l-1]||(score==exact[l-1]&&(key&ORD_MASK)<(keys[l-1]&ORD_MASK)))){keys[l]=keys[l-1];exact[l]=exact[l-1];l--;}keys[l]=key;exact[l]=score;}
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


static inline Vec gather_upper32(const double *a,Int idx){
 Vec lo=_mm512_permutex2var_pd(_mm512_loadu_pd(a),idx,_mm512_loadu_pd(a+8));
 Vec hi=_mm512_permutex2var_pd(_mm512_loadu_pd(a+16),idx,_mm512_loadu_pd(a+24));
 return _mm512_mask_blend_pd(_mm512_test_epi64_mask(idx,isplat(16)),lo,hi);
}
static inline Vec gather_child32(const double *a,Int ids){
 Vec lo=gather_upper32(a,ids),hi=gather_upper32(a+32,ids);
 return _mm512_mask_blend_pd(_mm512_test_epi64_mask(ids,isplat(32)),lo,hi);
}
static inline Int gather_upperi32(const uint64_t *a,Int idx){
 Int lo=_mm512_permutex2var_epi64(_mm512_loadu_si512(a),idx,_mm512_loadu_si512(a+8));
 Int hi=_mm512_permutex2var_epi64(_mm512_loadu_si512(a+16),idx,_mm512_loadu_si512(a+24));
 return _mm512_mask_blend_epi64(_mm512_test_epi64_mask(idx,isplat(16)),lo,hi);
}

/* The certified surrogate is used only for ordering. Every recurrence,
 * error/population admission, accumulated cost and exact tie recomputation
 * remains in the original binary64 arithmetic. Explicit FMA is permitted
 * only inside this helper; its error certificate allows either operation
 * graph. Only the first row depends on the child's first state. */
static inline __attribute__((always_inline)) void triangular_scores(const Surrogate *sur,const Vec t[12],Vec tm,Vec tp,Vec cm,Vec cp,double lambda,Vec *sm,Vec *sp){
 const double (*r)[12]=sur->r;const unsigned *perm=sur->perm;
 Vec shared=splat(0.);
#define ROW(I) do{Vec z=mul(splat(r[I][I]),t[perm[I]]);for(unsigned k=I+1;k<12;k++)z=_mm512_fmadd_pd(splat(r[I][k]),t[perm[k]],z);shared=_mm512_fmadd_pd(z,z,shared);}while(0)
 ROW(1);ROW(2);ROW(3);ROW(4);ROW(5);ROW(6);ROW(7);ROW(8);
#undef ROW
 Vec upper=mul(splat(r[0][1]),t[perm[1]]);
 for(unsigned k=2;k<12;k++)upper=_mm512_fmadd_pd(splat(r[0][k]),t[perm[k]],upper);
 Vec am=_mm512_fmadd_pd(splat(r[0][0]),tm,upper),ap=_mm512_fmadd_pd(splat(r[0][0]),tp,upper);
 *sm=plus(cm,mul(splat(lambda),_mm512_fmadd_pd(am,am,shared)));*sp=plus(cp,mul(splat(lambda),_mm512_fmadd_pd(ap,ap,shared)));
}
static inline __attribute__((always_inline)) int group(const BeamConfig *p,const Surrogate *sur,const Layer *parents,const uint8_t *order,unsigned i,unsigned n,double x,uint64_t sample,unsigned depth,Layer *dest,Selection *sel,BeamState *st){
 unsigned active=(1u<<n)-1u;
 Int ids=_mm512_cvtepu8_epi64(_mm_loadl_epi64((const __m128i*)(const void*)(order+i))),idx=_mm512_and_si512(ids,isplat(31));
 Vec a[12],t[12],v=splat(x),zero=splat(0.);
 Vec base=gather_upper32(parents->s0,idx);
 unsigned plusbit=_mm512_test_epi64_mask(ids,isplat(32));
 a[0]=depth?minus(base,_mm512_mask_blend_pd(plusbit,splat(-1.),splat(1.))):base;
 for(unsigned k=1;k<12;k++)a[k]=gather_upper32(parents->upper[k-1],idx);
 for(unsigned k=0;k<12;k++)v=plus(v,mul(splat(p->a[k]),a[k]));
 t[0]=plus(minus(mul(splat(p->d[0]),a[0]),mul(splat(p->k[0]),a[1])),splat(x));
 for(unsigned k=1;k<11;k++)t[k]=minus(plus(mul(splat(p->d[k]),a[k]),mul(splat(p->c[k]),a[k-1])),mul(splat(p->k[k]),a[k+1]));
 t[11]=plus(mul(splat(p->d[11]),a[11]),mul(splat(p->c[11]),a[10]));
 Vec tm=minus(t[0],splat(-1.)),tp=minus(t[0],splat(1.));
 Vec em=absvec(minus(splat(-1.),v)),ep=absvec(minus(splat(1.),v));
 /* Root and previous-layer guards bound every active parent. A failure
  * here discards the speculative plan before any output is committed.
  * Finite recurrence/cost/score bounds are proved in the R5 report. */
 unsigned domain=active;
 for(unsigned k=1;k<12;k++)domain&=_mm512_cmp_pd_mask(absvec(t[k]),splat(state_bounds[k]),_CMP_LE_OQ);
 if(domain!=active)return 0;
 unsigned okm=active&_mm512_cmp_pd_mask(em,splat(p->elimit),_CMP_LE_OQ)&_mm512_cmp_pd_mask(absvec(tm),splat(6.),_CMP_LE_OQ);
 unsigned okp=active&_mm512_cmp_pd_mask(ep,splat(p->elimit),_CMP_LE_OQ)&_mm512_cmp_pd_mask(absvec(tp),splat(6.),_CMP_LE_OQ);
 Int basepop=gather_upperi32(parents->population,idx);
 Int packed=depth?_mm512_mask_add_epi64(basepop,plusbit,basepop,isplat(UINT64_C(0x100000001))):basepop,rolls=_mm512_and_si512(packed,isplat(0xfffffffu)),pops=_mm512_srli_epi64(packed,32);
 Int pm=_mm512_sub_epi64(pops,_mm512_srli_epi64(rolls,27)),pp=_mm512_add_epi64(pm,isplat(1));
 Int rm=_mm512_and_si512(_mm512_slli_epi64(rolls,1),isplat(0xfffffffu));
 if(sample>=27){okm&=_mm512_cmp_epu64_mask(pm,isplat(4),_MM_CMPINT_GE)&_mm512_cmp_epu64_mask(pm,isplat(24),_MM_CMPINT_LE);okp&=_mm512_cmp_epu64_mask(pp,isplat(4),_MM_CMPINT_GE)&_mm512_cmp_epu64_mask(pp,isplat(24),_MM_CMPINT_LE);}
 st->branches+=(unsigned)__builtin_popcount(okm)+(unsigned)__builtin_popcount(okp);
 if(!(okm|okp))return 1;
 for(unsigned k=1;k<12;k++)_mm512_storeu_pd(dest->upper[k-1]+i,t[k]);
 Vec oldcost=gather_child32(parents->cost,ids);
 Vec om=_mm512_max_pd(minus(em,splat(1.)),zero),op=_mm512_max_pd(minus(ep,splat(1.)),zero);
 Vec cm=plus(plus(oldcost,mul(em,em)),mul(mul(splat(4.),om),om));
 Vec cp=plus(plus(oldcost,mul(ep,ep)),mul(mul(splat(4.),op),op));
 Vec sm,sp;
 triangular_scores(sur,t,tm,tp,cm,cp,p->lambda,&sm,&sp);
 _mm512_storeu_pd(dest->s0+i,t[0]);
 _mm512_storeu_pd(dest->cost+i,cm);_mm512_storeu_pd(dest->cost+32+i,cp);
 _mm512_storeu_si512((void*)(dest->population+i),_mm512_or_si512(rm,_mm512_slli_epi64(pm,32)));
 if((okm&~_mm512_cmp_pd_mask(sm,splat(SCORE_LIMIT),_CMP_LT_OQ))||(okp&~_mm512_cmp_pd_mask(sp,splat(SCORE_LIMIT),_CMP_LT_OQ)))return 0;
 __m256i ord=_mm256_add_epi32(_mm256_set1_epi32(2*i),_mm256_setr_epi32(0,2,4,6,8,10,12,14));
 __m256i bm=_mm512_maskz_cvttpd_epu32(okm,_mm512_maskz_mul_pd(okm,sm,splat(BIN_SCALE))),bp=_mm512_maskz_cvttpd_epu32(okp,_mm512_maskz_mul_pd(okp,sp,splat(BIN_SCALE)));
 __m256i km=_mm256_mask_mov_epi32(_mm256_set1_epi32(-1),okm,_mm256_or_si256(_mm256_slli_epi32(bm,6),ord));
 __m256i kp=_mm256_mask_mov_epi32(_mm256_set1_epi32(-1),okp,_mm256_or_si256(_mm256_slli_epi32(bp,6),_mm256_or_si256(ord,_mm256_set1_epi32(1))));
 sel->blocks[i/8]=_mm512_inserti64x4(_mm512_castsi256_si512(km),kp,1);
 sel->n+=(unsigned)__builtin_popcount(okm)+(unsigned)__builtin_popcount(okp);return 1;
}
extern int beam12_triangular_process(const BeamConfig *,BeamState *,const double *,size_t,size_t,int8_t *,size_t *);
#ifdef BEAM5_STATS
uint64_t beam5_retries,beam5_plans;
#endif
static int admission(const BeamConfig *p,BeamState *s,const double *in,size_t available,size_t commit,int8_t *out,size_t *done){
 if(!cfg(p)||!s||!in||!out||!done||available>SIZE_MAX/8||commit>available||available-commit<p->h-1||commit>INT64_MAX)return BEAM_ARGUMENT;
 if(overlap(s,sizeof(*s),in,available*8)||overlap(s,sizeof(*s),out,commit)||overlap(p,sizeof(*p),s,sizeof(*s))||overlap(p,sizeof(*p),out,commit)||overlap(in,available*8,out,commit)||overlap(done,sizeof(*done),p,sizeof(*p))||overlap(done,sizeof(*done),s,sizeof(*s))||overlap(done,sizeof(*done),in,available*8)||overlap(done,sizeof(*done),out,commit))return BEAM_ARGUMENT;
 *done=0;if(!env())return BEAM_ENV;if(beam12_validate(s)||s->status||commit>(uint64_t)INT64_MAX-s->samples||s->samples+commit>(UINT64_MAX/(2*64*64)))return BEAM_STATE;
 for(size_t i=0;i<available;i++)if(!isfinite(in[i])||fabs(in[i])>.5+0x1p-28)return BEAM_INPUT;
 return 0;
}

static inline __attribute__((always_inline)) int frozen_process(const BeamConfig *p,const Surrogate *sur,BeamState *s,const double *in,size_t available,size_t commit,int8_t *out,size_t *done){
 (void)available;
 /* Zero initialization also makes full-vector permutes over unused
    slots defined. One byte per rank per depth records ancestry. */
 Layer pp[2]={0};uint8_t order[65][64]={{0}};
 while(*done<commit){
  unsigned len=p->h,m=1,ix=0;Layer *root=&pp[0];root->s0[0]=s->s[0];root->cost[0]=0.;root->population[0]=s->rolling|((uint64_t)s->pop<<32);for(unsigned k=1;k<12;k++)root->upper[k-1][0]=s->s[k];order[0][0]=0;
  uint64_t saved_branches=s->branches;s->plans++;int retry=0;
#ifdef BEAM5_STATS
  beam5_plans++;
#endif
  for(unsigned k=0;k<12;k++)if(fabs(s->s[k])>state_bounds[k])retry=1;
  for(unsigned j=0;j<len&&!retry;j++){
   Selection sel;sel.n=0;unsigned nb=1;while(nb<(m+7)/8)nb*=2;for(unsigned k=0;k<nb;k++)sel.blocks[k]=empty_keys();double x=in[*done+j];
   for(unsigned i=0;i<m;i+=LANES){unsigned n=m-i<LANES?m-i:LANES;if(!group(p,sur,&pp[ix],order[j],i,n,x,s->samples+j,j,&pp[1-ix],&sel,s)){retry=1;break;}}
   if(retry)break;
   ix=1-ix;m=sel.n<p->w?sel.n:p->w;if(!m){s->status=BEAM_EXHAUSTION;s->failed_depth=j;return s->status;}
   unsigned ambiguity_bins=1+(unsigned)(2*sur->err*BIN_SCALE);unsigned resolved=sort_layer(&sel,nb,ambiguity_bins);resolve(p,&pp[ix],&sel,resolved,m,order[j+1],ambiguity_bins);
  }
  if(retry){
   /* No samples or committed telemetry have changed. Only the plan and
    * branch counts were speculative; roll them back before ordered R4. */
#ifdef BEAM5_STATS
   beam5_retries++;
#endif
   s->branches=saved_branches;s->plans--;size_t n=p->stride;if(n>commit-*done)n=commit-*done;size_t advanced=0;int rc=beam12_triangular_process(p,s,in+*done,n+p->h-1,n,out+*done,&advanced);*done+=advanced;if(rc)return rc;continue;
  }
  uint64_t bits=0;unsigned rank=0;for(unsigned j=len;j>0;j--){unsigned id=order[j][rank];bits|=(uint64_t)(id>>5)<<(j-1);rank=id&31;}size_t n=p->stride;if(n>commit-*done)n=commit-*done;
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

static int match(const BeamConfig *p,const BeamConfig *c){
 return p&&p->h==c->h&&p->w==c->w&&p->stride==c->stride&&p->pn==c->pn&&p->lambda==c->lambda&&p->elimit==c->elimit&&
 !memcmp(p->a,c->a,sizeof(c->a))&&!memcmp(p->d,c->d,sizeof(c->d))&&!memcmp(p->c,c->c,sizeof(c->c))&&!memcmp(p->k,c->k,sizeof(c->k))&&!memcmp(p->proj,c->proj,15*12*sizeof(double));
}
int beam12_process(const BeamConfig *p,BeamState *s,const double *in,size_t available,size_t commit,int8_t *out,size_t *done){
 if(match(p,&frozen_configs[0])){int rc=admission(p,s,in,available,commit,out,done);if(rc)return rc;return frozen_process(&frozen_configs[0],&surrogates[0],s,in,available,commit,out,done);}
 if(match(p,&frozen_configs[1])){int rc=admission(p,s,in,available,commit,out,done);if(rc)return rc;return frozen_process(&frozen_configs[1],&surrogates[1],s,in,available,commit,out,done);}
 return beam12_triangular_process(p,s,in,available,commit,out,done);
}
