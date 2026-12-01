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
static inline double terminal(const BeamConfig *p,const double *s){double v=0.;for(unsigned j=0;j<p->pn;j++){double a=dot(p->proj[j],s,0.);v+=a*a;}return v;}
static void insert(Path *p,unsigned *n,unsigned w,const Path *v){unsigned j=*n;if(j==w){if(v->score>=p[w-1].score)return;j=w-1;}else ++*n;while(j>0&&v->score<p[j-1].score){p[j]=p[j-1];--j;}p[j]=*v;}
static inline int population(uint32_t rolling,uint32_t pop,int q,uint64_t sample,uint32_t *r,uint32_t *p){*p=pop-((rolling>>27)&1u)+(q>0);*r=((rolling<<1)|(q>0))&0xfffffffu;return sample<27||(*p>=4&&*p<=24);}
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
   for(unsigned i=0;i<m;i++){
    Path *old=&pp[ix][i];double v=dot(p->a,old->s,x);
    if(!isfinite(v))continue;
    for(int q=-1;q<=1;q+=2){
     double e=fabs(q-v);if(!(e<=p->elimit))continue;Path z;
     if(!population(old->rolling,old->pop,q,s->samples+j,&z.rolling,&z.pop)||!next(p,old->s,x,q,z.s))continue;
     double over=fmax(0.,e-1.);z.cost=old->cost+e*e+4*over*over;z.score=z.cost+p->lambda*terminal(p,z.s);z.bits=old->bits|((uint64_t)(q>0)<<j);s->branches++;
     if(isfinite(z.score))insert(pp[1-ix],&nm,p->w,&z);
    }
   }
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
