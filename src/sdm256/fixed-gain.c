/* Short-block condensed quadratic controller; experimental, NOT bit-equivalent.
 * No priority heap. Enumerate a finite word alphabet, order by a precomputed
 * quadratic, and check actual ordered binary64 trajectories before commitment.
 * An empty legal alphabet is terminal search exhaustion. */
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <math.h>
#include <float.h>
#include <fenv.h>
#if defined(__SSE2__)
#include <xmmintrin.h>
#endif
#if defined(__AVX2__)
#include <immintrin.h>
#endif
#if defined(__FAST_MATH__) || FLT_RADIX!=2 || DBL_MANT_DIG!=53 || FLT_EVAL_METHOD!=0
#error strict binary64 required
#endif
#define DIM 19
#define HM 8
#define WM (1u<<HM)
#define PM 256
/* Planner-only state: 8 physical coordinates, running balance, 10 projections.
 * phase is samples modulo period. No persistent path or recovery machinery. */
typedef struct { double q[DIM]; uint64_t samples; uint32_t history; } State;
typedef struct { uint64_t samples,ones; uint32_t minpop,maxpop; double peak[8],peak_q,peak_balance; uint64_t plans,words_tested; } Stats;
/* Runtime table: phase-major arrays, actual sizes depend on h and period. */
typedef struct {
 double coef[4][4]; unsigned h,commit,period,short_group,long_group;
 const double *center,*v,*d,*bias,*short_phi,*long_phi;
} Plan;
static int fp_ok(void){
 if(fegetround()!=FE_TONEAREST)return 0;
#if defined(__SSE2__)
 if(_mm_getcsr()&((1u<<15)|(1u<<6)))return 0;
#elif defined(__aarch64__)
 uint64_t fpcr;__asm__ volatile("mrs %0, fpcr":"=r"(fpcr));if(fpcr&((1ull<<24)|(1ull<<19)|1ull))return 0;
#else
 volatile double a=DBL_MIN,b=.5;if(a*b==0)return 0;
#endif
 return 1;
}
static inline double fb(const double*s){return s[0]+(s[2]+(s[4]+s[6]));}
static inline void advance(const Plan*p,const double*s,double d,double*n){
 double t3=s[6],t2=s[4]+t3,t1=s[2]+t2,t0=s[0]+t1;
 double v[5]={d-t0,d-t1,d-t2,d-t3,d};
 for(unsigned j=0;j<4;j++){
  n[2*j]=(p->coef[j][0]*v[j]-p->coef[j][2]*v[j+1])+s[2*j+1];
  n[2*j+1]=p->coef[j][1]*v[j]-p->coef[j][3]*v[j+1];
 }
}
static inline unsigned bit_at(unsigned word,unsigned j){return (word>>j)&1u;}
/* Check every speculative state against the unchanged hard bounds. */
static int legal(const Plan*p,const State*st,const double*x,unsigned h,unsigned w){
 double s[8],n[8],dc=st->q[8];memcpy(s,st->q,sizeof s);uint32_t hist=st->history;
 for(unsigned j=0;j<h;j++){
  double q=x[j]+fb(s);if(!(fabs(q)<=4.))return 0;
  unsigned b=bit_at(w,j);double d=(b?1.:-1.)-x[j];dc+=d;if(!(fabs(dc)<=6.))return 0;
  hist=((hist<<1)|b)&0x0fffffffu;unsigned pop=(unsigned)__builtin_popcount(hist);
  if(st->samples+j>=27&&(pop<4||pop>24))return 0;
  advance(p,s,d,n);for(unsigned k=0;k<8;k++)if(!(fabs(n[k])<=8.))return 0;
  memcpy(s,n,sizeof s);
 }
 return 1;
}
/* Rank all words using precomputed codeword quadratic constants and one
 * gradient per bit.  Recurrence is over words, not physical samples. */
static void scores(unsigned h,const double *bias,const double*g,double*out){
 double sum=0.;for(unsigned k=0;k<h;k++)sum-=g[k];
 double delta[WM];delta[0]=sum;
 for(unsigned k=0;k<h;k++){
  unsigned m=1u<<k;double d=2.*g[k];
  for(unsigned j=0;j<m;j++)delta[m+j]=delta[j]+d;
 }
 for(unsigned w=0;w<(1u<<h);w++)out[w]=bias[w]+delta[w];
}
static int choose(const Plan*p,const State*st,const double*x,unsigned *winner,uint64_t *attempts){
 const unsigned h=p->h,phase=(unsigned)(st->samples%p->period),nw=1u<<h;
 const double *a=p->center+(size_t)phase*h*DIM,*v=p->v+(size_t)phase*h*h,*d=p->d+(size_t)phase*h,*bias=p->bias+(size_t)phase*nw;
 double z[HM],g[HM]={0},rank[WM];
 for(unsigned j=0;j<h;j++){
  double t=0.;for(unsigned k=0;k<DIM;k++)t+=a[j*DIM+k]*st->q[k];
  for(unsigned k=0;k<=j;k++)t-=v[j*h+k]*x[k];
  z[j]=2.*d[j]*t;
 }
 for(unsigned k=0;k<h;k++)for(unsigned j=k;j<h;j++)g[k]+=v[j*h+k]*z[j];
 scores(h,bias,g,rank);
 for(unsigned count=0;count<nw;count++){
  unsigned w=0;double best=INFINITY;
  for(unsigned k=0;k<nw;k++)if(rank[k]<best){best=rank[k];w=k;}
  if(!isfinite(best))return 0;
  ++*attempts;
  if(legal(p,st,x,h,w)){*winner=w;return 1;}
  rank[w]=INFINITY;
 }
 return 0;
}
/* Commit only the selected prefix. No reset or replacement of physical state.
 * The 10 projection coordinates are updated from the actual committed error. */
int block_run(const Plan*p,State*st,const double*input,double dc,int8_t*out,size_t n,size_t available,Stats*r){
 if(!p||!st||!r)return 1;memset(r,0,sizeof *r);r->minpop=28;
 if(!fp_ok())return 4;
 if(!p->h||p->h>HM||!p->commit||p->commit>p->h||!p->period||p->period>PM||!p->short_group||!p->long_group||p->period%p->short_group||p->period%p->long_group||!p->center||!p->v||!p->d||!p->bias||!p->short_phi||!p->long_phi||n%p->commit||n>UINT64_MAX-st->samples||(!input&&!(fabs(dc)<=.5))||(input&&(available<n||available-n<p->h-p->commit)))return 1;
 for(unsigned k=0;k<DIM;k++)if(!isfinite(st->q[k]))return 1;
 for(unsigned k=0;k<8;k++)if(fabs(st->q[k])>8.)return 2;
 if(fabs(st->q[8])>6.||st->history&~0x0fffffffu)return 2;
 for(size_t i=0;i<n;i+=p->commit){
  double x[HM];for(unsigned j=0;j<p->h;j++){x[j]=input?input[i+j]:dc;if(!(fabs(x[j])<=.5))return 1;}
  unsigned w;if(!choose(p,st,x,&w,&r->words_tested))return 5;++r->plans;
  for(unsigned j=0;j<p->commit;j++){
   unsigned b=bit_at(w,j),phase=(unsigned)(st->samples%p->period);double y=b?1.:-1.,q=x[j]+fb(st->q),e=y-q,d=y-x[j],ns[8];
   if(!(fabs(q)<=4.))return 2;
   double balance=st->q[8]+d;if(!(fabs(balance)<=6.))return 2;
   uint32_t hist=((st->history<<1)|b)&0x0fffffffu;unsigned pop=(unsigned)__builtin_popcount(hist);
   if(st->samples>=27&&(pop<4||pop>24))return 3;
   advance(p,st->q,d,ns);for(unsigned k=0;k<8;k++)if(!(fabs(ns[k])<=8.))return 2;
   unsigned si=phase%p->short_group,li=phase%p->long_group;
   double mem[10];for(unsigned k=0;k<4;k++)mem[k]=si+1==p->short_group?0.:st->q[9+k]+p->short_phi[si*4+k]*e;
   for(unsigned k=0;k<6;k++)mem[4+k]=li+1==p->long_group?0.:st->q[13+k]+p->long_phi[li*6+k]*e;
   for(unsigned k=0;k<10;k++)if(!isfinite(mem[k]))return 2;
   memcpy(st->q,ns,sizeof ns);st->q[8]=balance;memcpy(st->q+9,mem,sizeof mem);st->history=hist;
   if(st->samples>=27){if(pop<r->minpop)r->minpop=pop;if(pop>r->maxpop)r->maxpop=pop;}
   ++st->samples;++r->samples;r->ones+=b;if(out)out[i+j]=(int8_t)y;
   for(unsigned k=0;k<8;k++)if(fabs(ns[k])>r->peak[k])r->peak[k]=fabs(ns[k]);
   if(fabs(q)>r->peak_q)r->peak_q=fabs(q);if(fabs(balance)>r->peak_balance)r->peak_balance=fabs(balance);
  }
 }
 return 0;
}
/* Independent fast stationary controller. Same physical recurrence and caps,
 * no alternate-bit rescue. The policy uses a declared gain vector; q and the
 * policy input are both checked against the quantizer cap. */
int direct_run(const Plan*p,const double*gain,State*st,const double*input,double dc,int8_t*out,size_t n,Stats*r){
 if(!p||!gain||!st||!r)return 1;memset(r,0,sizeof *r);r->minpop=28;
 if(!fp_ok())return 4;
 if(n>UINT64_MAX-st->samples||(!input&&!(fabs(dc)<=.5))||st->history&~0x0fffffffu)return 1;
 for(unsigned k=0;k<8;k++)if(!(fabs(st->q[k])<=8.)||gain[k]!=(k%2?0.:1.))return 1;
 if(!(fabs(st->q[8])<=6.))return 1;
 double s[8];memcpy(s,st->q,sizeof s);double balance=st->q[8];uint32_t hist=st->history;uint64_t count=st->samples;int rc=0;
 for(size_t i=0;i<n;i++){
  double x=input?input[i]:dc;if(!(fabs(x)<=.5)){rc=1;break;}
  /* Finite bounded states and fixed 1,0 gains: omit exact zero products
   * and initial +0; only signed-zero sign can change, never >=0 or fabs.
   * Preserve LEFT association of policy input, RIGHT association of q. */
  double q=x+fb(s),u=((s[0]+s[2])+s[4])+s[6];u+=x;
  if(!(fabs(q)<=4.&&fabs(u)<=4.)){rc=2;break;}
  unsigned b=u>=0.;double y=b?1.:-1.,d=y-x,bd=balance+d,ns[8];
  if(!(fabs(bd)<=6.)){rc=2;break;}
  uint32_t h=((hist<<1)|b)&0x0fffffffu;unsigned pop=(unsigned)__builtin_popcount(h);
  if(count>=27&&(pop<4||pop>24)){rc=3;break;}
  advance(p,s,d,ns);unsigned ok=1;for(unsigned k=0;k<8;k++)ok&=fabs(ns[k])<=8.;if(!ok){rc=2;break;}
  memcpy(s,ns,sizeof s);balance=bd;hist=h;
  if(count>=27){if(pop<r->minpop)r->minpop=pop;if(pop>r->maxpop)r->maxpop=pop;}
  ++count;++r->samples;r->ones+=b;if(out)out[i]=(int8_t)y;
  for(unsigned k=0;k<8;k++)if(fabs(s[k])>r->peak[k])r->peak[k]=fabs(s[k]);
  if(fabs(q)>r->peak_q)r->peak_q=fabs(q);if(fabs(u)>r->peak_q)r->peak_q=fabs(u);if(fabs(balance)>r->peak_balance)r->peak_balance=fabs(balance);
 }
 memcpy(st->q,s,sizeof s);st->q[8]=balance;st->history=hist;st->samples=count;return rc;
}
