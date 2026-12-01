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
typedef struct {double s[12],cost,score;uint64_t bits;uint32_t rolling,pop;} Path;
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
static void insert(Path *p,unsigned *n,unsigned w,const Path *v){unsigned j=*n;if(j==w){if(v->score>=p[w-1].score)return;j=w-1;}else ++*n;while(j>0&&v->score<p[j-1].score){p[j]=p[j-1];--j;}p[j]=*v;}
static inline int population(uint32_t rolling,uint32_t pop,int q,uint64_t sample,uint32_t *r,uint32_t *p){*p=pop-((rolling>>27)&1u)+(q>0);*r=((rolling<<1)|(q>0))&0xfffffffu;return sample<27||(*p>=4&&*p<=24);}
/* Four parents per group. Inactive lanes are initialized from the first
 * parent and ignored. Each lane independently performs the original recurrence.
 * Evaluation of speculative rejected paths is harmless under masked FP traps;
 * as in R1, arithmetic exception flags are not part of the state contract. */
static inline __m256d splat(double x){return _mm256_set1_pd(x);}
static inline __m256d abs4(__m256d x){return _mm256_andnot_pd(splat(-0.),x);}
static inline __m256d plus(__m256d a,__m256d b){return _mm256_add_pd(a,b);}
static inline __m256d minus(__m256d a,__m256d b){return _mm256_sub_pd(a,b);}
static inline __m256d mul(__m256d a,__m256d b){return _mm256_mul_pd(a,b);}
static inline __m256d gather(const Path *p,unsigned i,unsigned n,unsigned k){
 return _mm256_set_pd(p[i+(n>3?3:0)].s[k],p[i+(n>2?2:0)].s[k],p[i+(n>1?1:0)].s[k],p[i].s[k]);
}
static inline void group(const BeamConfig *p,const Path *parents,unsigned i,unsigned n,double x,uint64_t sample,unsigned j,Path *dest,unsigned *nm,BeamState *st){
 __m256d a[12],t[12],v=splat(x),zero=splat(0.);
 if(n==4){
  for(unsigned k=0;k<12;k+=4){
   __m256d x0=_mm256_loadu_pd(parents[i].s+k),x1=_mm256_loadu_pd(parents[i+1].s+k),x2=_mm256_loadu_pd(parents[i+2].s+k),x3=_mm256_loadu_pd(parents[i+3].s+k);
   __m256d u0=_mm256_unpacklo_pd(x0,x1),u1=_mm256_unpackhi_pd(x0,x1),u2=_mm256_unpacklo_pd(x2,x3),u3=_mm256_unpackhi_pd(x2,x3);
   a[k]=_mm256_permute2f128_pd(u0,u2,0x20);a[k+1]=_mm256_permute2f128_pd(u1,u3,0x20);a[k+2]=_mm256_permute2f128_pd(u0,u2,0x31);a[k+3]=_mm256_permute2f128_pd(u1,u3,0x31);
  }
 }else for(unsigned k=0;k<12;k++)a[k]=gather(parents,i,n,k);
 for(unsigned k=0;k<12;k++)v=plus(v,mul(splat(p->a[k]),a[k]));
 t[0]=plus(minus(mul(splat(p->d[0]),a[0]),mul(splat(p->k[0]),a[1])),splat(x));
 for(unsigned k=1;k<11;k++)t[k]=minus(plus(mul(splat(p->d[k]),a[k]),mul(splat(p->c[k]),a[k-1])),mul(splat(p->k[k]),a[k+1]));
 t[11]=plus(mul(splat(p->d[11]),a[11]),mul(splat(p->c[11]),a[10]));
 __m256d tminus=minus(t[0],splat(-1.)),tplus=minus(t[0],splat(1.));
 __m256d em=abs4(minus(splat(-1.),v)),ep=abs4(minus(splat(1.),v));
 double states[12][4],s0[2][4];
 _mm256_storeu_pd(s0[0],tminus);_mm256_storeu_pd(s0[1],tplus);
 __m256d finite=_mm256_cmp_pd(abs4(v),splat(DBL_MAX),_CMP_LE_OQ);
 for(unsigned k=1;k<12;k++){_mm256_storeu_pd(states[k],t[k]);finite=_mm256_and_pd(finite,_mm256_cmp_pd(abs4(t[k]),splat(DBL_MAX),_CMP_LE_OQ));}
 __m256d f0=_mm256_and_pd(finite,_mm256_and_pd(_mm256_cmp_pd(em,splat(p->elimit),_CMP_LE_OQ),_mm256_cmp_pd(abs4(tminus),splat(6.),_CMP_LE_OQ)));
 __m256d f1=_mm256_and_pd(finite,_mm256_and_pd(_mm256_cmp_pd(ep,splat(p->elimit),_CMP_LE_OQ),_mm256_cmp_pd(abs4(tplus),splat(6.),_CMP_LE_OQ)));
 unsigned ok[2]={(unsigned)_mm256_movemask_pd(f0)&((1u<<n)-1u),(unsigned)_mm256_movemask_pd(f1)&((1u<<n)-1u)};uint32_t rolls[2][4],pops[2][4];
 for(unsigned l=0;l<n;l++)for(unsigned b=0;b<2;b++)if(ok[b]&(1u<<l)){
  if(population(parents[i+l].rolling,parents[i+l].pop,b?1:-1,sample,&rolls[b][l],&pops[b][l]))st->branches++;
  else ok[b]&=~(1u<<l);
 }
 if(!(ok[0]|ok[1]))return;
 __m256d oldcost=_mm256_set_pd(parents[i+(n>3?3:0)].cost,parents[i+(n>2?2:0)].cost,parents[i+(n>1?1:0)].cost,parents[i].cost);
 __m256d om=_mm256_max_pd(minus(em,splat(1.)),zero),op=_mm256_max_pd(minus(ep,splat(1.)),zero);
 __m256d cm=plus(plus(oldcost,mul(em,em)),mul(mul(splat(4.),om),om));
 __m256d cp=plus(plus(oldcost,mul(ep,ep)),mul(mul(splat(4.),op),op));
 /* If the score lower bound already loses to the current cutoff, the path
    also loses to every later cutoff. Preserve the branch count above. */
 if(*nm==p->w){__m256d cut=splat(dest[*nm-1].score);ok[0]&=~(unsigned)_mm256_movemask_pd(_mm256_cmp_pd(cm,cut,_CMP_GE_OQ));ok[1]&=~(unsigned)_mm256_movemask_pd(_mm256_cmp_pd(cp,cut,_CMP_GE_OQ));}
 if(!(ok[0]|ok[1]))return;
 __m256d vm=zero,vp=zero;
 for(unsigned r=0;r<p->pn;r++){
  __m256d c0=splat(p->proj[r][0]),am=plus(zero,mul(c0,tminus)),ap=plus(zero,mul(c0,tplus));
#define PROJ(K) do{__m256d m=mul(splat(p->proj[r][K]),t[K]);am=plus(am,m);ap=plus(ap,m);}while(0)
  PROJ(1);PROJ(2);PROJ(3);PROJ(4);PROJ(5);PROJ(6);PROJ(7);PROJ(8);PROJ(9);PROJ(10);PROJ(11);
#undef PROJ
  vm=plus(vm,mul(am,am));vp=plus(vp,mul(ap,ap));
  if((r&3u)==3u && *nm==p->w){
   __m256d cut=splat(dest[*nm-1].score),lam=splat(p->lambda);
   ok[0]&=~(unsigned)_mm256_movemask_pd(_mm256_cmp_pd(plus(cm,mul(lam,vm)),cut,_CMP_GE_OQ));
   ok[1]&=~(unsigned)_mm256_movemask_pd(_mm256_cmp_pd(plus(cp,mul(lam,vp)),cut,_CMP_GE_OQ));
   if(!(ok[0]|ok[1]))return;
  }
 }
 double cost[2][4],score[2][4];_mm256_storeu_pd(cost[0],cm);_mm256_storeu_pd(cost[1],cp);
 _mm256_storeu_pd(score[0],plus(cm,mul(splat(p->lambda),vm)));_mm256_storeu_pd(score[1],plus(cp,mul(splat(p->lambda),vp)));
 for(unsigned l=0;l<n;l++)for(unsigned b=0;b<2;b++){
  if(!(ok[b]&(1u<<l))||!isfinite(score[b][l]))continue;
  if(*nm==p->w && score[b][l]>=dest[*nm-1].score)continue;
  Path z;z.s[0]=s0[b][l];for(unsigned k=1;k<12;k++)z.s[k]=states[k][l];z.cost=cost[b][l];z.score=score[b][l];z.rolling=rolls[b][l];z.pop=pops[b][l];z.bits=parents[i+l].bits|((uint64_t)b<<j);insert(dest,nm,p->w,&z);
 }
}
int beam12_process(const BeamConfig *p,BeamState *s,const double *in,size_t available,size_t commit,int8_t *out,size_t *done){
 if(!cfg(p)||!s||!in||!out||!done||available>SIZE_MAX/8||commit>available||available-commit<p->h-1||commit>INT64_MAX)return BEAM_ARGUMENT;
 if(overlap(s,sizeof(*s),in,available*8)||overlap(s,sizeof(*s),out,commit)||overlap(p,sizeof(*p),s,sizeof(*s))||overlap(p,sizeof(*p),out,commit)||overlap(in,available*8,out,commit)||overlap(done,sizeof(*done),p,sizeof(*p))||overlap(done,sizeof(*done),s,sizeof(*s))||overlap(done,sizeof(*done),in,available*8)||overlap(done,sizeof(*done),out,commit))return BEAM_ARGUMENT;
 *done=0;if(!env())return BEAM_ENV;if(beam12_validate(s)||s->status||commit>(uint64_t)INT64_MAX-s->samples||s->samples+commit>(UINT64_MAX/(2*64*64)))return BEAM_STATE;
 for(size_t i=0;i<available;i++)if(!isfinite(in[i])||fabs(in[i])>.5+0x1p-28)return BEAM_INPUT;
 /* Every nonterminal caller chunk is a multiple of stride. Last partial
    chunk still plans H future samples; input producer supplies H-1 lookahead. */
 Path pp[2][BEAM12_WMAX];
 while(*done<commit){
  unsigned len=p->h,m=1,ix=0;Path *root=&pp[0][0];memset(root,0,sizeof(*root));memcpy(root->s,s->s,sizeof(root->s));root->rolling=s->rolling;root->pop=s->pop;
  s->plans++;
  for(unsigned j=0;j<len;j++){
   unsigned nm=0;double x=in[*done+j];
   for(unsigned i=0;i<m;i+=4){unsigned n=m-i<4?m-i:4;group(p,pp[ix],i,n,x,s->samples+j,j,pp[1-ix],&nm,s);}
   ix=1-ix;m=nm;if(!m){s->status=BEAM_EXHAUSTION;s->failed_depth=j;return s->status;}
  }
  uint64_t bits=pp[ix][0].bits;size_t n=p->stride;if(n>commit-*done)n=commit-*done;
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
