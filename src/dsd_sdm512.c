/* Dispatch, commit and bounded streaming for the 96/96 R15 controller.
 * Failed blocks publish neither decisions nor state. EOF plans against
 * positive-zero extension but commits only the actual samples. */
#include "dsd_sdm512.h"
#include <fenv.h>
#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#if defined(__SSE2__)
#include <xmmintrin.h>
#include <emmintrin.h>
#endif
#if defined(__FAST_MATH__) || FLT_RADIX!=2 || DBL_MANT_DIG!=53 || FLT_EVAL_METHOD!=0
#error strict binary64 required
#endif
#ifdef SDM512_X86
#include <cpuid.h>
static unsigned long long x86_os_state(void)
{
  unsigned a,b,c,d,lo,hi;
  if(!__get_cpuid(1,&a,&b,&c,&d) || (c&((1u<<27)|(1u<<28)))!=((1u<<27)|(1u<<28)))return 0;
  __asm__ volatile("xgetbv" : "=a"(lo),"=d"(hi) : "c"(0));
  return ((unsigned long long)hi<<32)|lo;
}
#endif
#define DECL(t) extern int lsx_sdm512_##t##_plan(const lsx_sdm512_state *,const double *,uint64_t [2],uint64_t *,unsigned *)
DECL(portable);
#ifdef SDM512_X86
DECL(avx);DECL(avx2);
#endif
#ifdef SDM512_AVX512
DECL(avx512);
extern int lsx_sdm512_avx512_commit(lsx_sdm512_state *,const double *,const uint64_t [2],size_t,int8_t *);
extern unsigned lsx_sdm512_lanes_plan(unsigned,lsx_sdm512_state *const [2],const double *const [2],uint64_t [2][2],uint64_t [2]);
#endif
typedef struct {
  struct {double a[8],g[4],cap[8],v_cap;} c;
  unsigned h,commit,width;
  double safe8[8],factor_d[96],factor_k[96][12];
} beam_cfg;
#include "sdm512/config-data.h"
static int fp_ok(void)
{
  if(fegetround()!=FE_TONEAREST)return 0;
#if defined(__SSE2__)
  if(_mm_getcsr()&0xe040u)return 0;
#endif
#if defined(__aarch64__)
  uint64_t fpcr;
  __asm__ volatile("mrs %0, fpcr" : "=r"(fpcr));
  if(fpcr&((UINT64_C(1)<<24)|(UINT64_C(3)<<22)|(UINT64_C(1)<<19)|1u))return 0;
#endif
  return 1;
}
static int scalar_commit(lsx_sdm512_state *,const double *,const uint64_t [2],size_t,int8_t *);
int lsx_sdm512_init(lsx_sdm512 *p)
{
  if(!p)return LSX_SDM512_ARGUMENT;
  memset(p,0,sizeof *p);
  const char *force=getenv("SOX_DSD_SDM512_BACKEND");
  int automatic=!force||!strcmp(force,"auto");
  if(!fp_ok())return p->status=LSX_SDM512_FP;
#ifdef SDM512_X86
  unsigned long long xcr0=x86_os_state();
#endif
#ifdef SDM512_AVX512
  if((automatic||!strcmp(force,"avx512")) && (xcr0&0xe6u)==0xe6u && __builtin_cpu_supports("avx512f") &&
      __builtin_cpu_supports("avx512dq") && __builtin_cpu_supports("avx512vl") &&
      __builtin_cpu_supports("avx512vpopcntdq") && __builtin_cpu_supports("avx2") &&
      __builtin_cpu_supports("popcnt") && __builtin_cpu_supports("avx")){
    p->plan=lsx_sdm512_avx512_plan;p->commit=lsx_sdm512_avx512_commit;p->backend="sdm512-r15-avx512";
    /* A forced backend runs its reference planner only; so does
     * SOX_DSD_SDM_LANES=0 (dsd_sdm_lanes.c). */
    const char *lanes=getenv("SOX_DSD_SDM_LANES");
    p->lanes=automatic&&(!lanes||strcmp(lanes,"0"));
  }
#endif
#ifdef SDM512_X86
  if(!p->plan&&(automatic||!strcmp(force,"avx2"))&&(xcr0&6u)==6u&&__builtin_cpu_supports("avx2")&&__builtin_cpu_supports("avx")){
    p->plan=lsx_sdm512_avx2_plan;p->backend="sdm512-r15-avx2";
  }
  if(!p->plan&&(automatic||!strcmp(force,"avx"))&&(xcr0&6u)==6u&&__builtin_cpu_supports("avx")){
    p->plan=lsx_sdm512_avx_plan;p->backend="sdm512-r15-avx";
  }
#endif
  if(!p->plan&&(automatic||!strcmp(force,"portable"))){
    p->plan=lsx_sdm512_portable_plan;p->backend="sdm512-r15-portable";
  }
  if(!p->commit)p->commit=scalar_commit;
  return p->plan?LSX_SDM512_OK:(p->status=LSX_SDM512_ARGUMENT);
}
static int scalar_commit(lsx_sdm512_state *next,const double *input,const uint64_t chosen[2],size_t real,int8_t *decisions)
{
  const double *a=r15_config.c.a,*g=r15_config.c.g,*cap=r15_config.c.cap;
  for(size_t i=0;i<real;i++){
    unsigned bit=(unsigned)((chosen[i/64]>>(i%64))&1u);
    double x=input[i],y=bit?1.:-1.,v=x,z[8];
    for(unsigned j=0;j<8;j++)v=v+a[j]*next->z[j];
    z[0]=((next->z[0]-g[0]*next->z[1])+x)-y;
    for(unsigned j=1;j<8;j++){
      z[j]=next->z[j]+next->z[j-1];if(!(j&1))z[j]=z[j]-g[j/2]*next->z[j+1];
    }
    if(!(fabs(v)<=r15_config.c.v_cap))return LSX_SDM512_INTERNAL;
    for(unsigned j=0;j<8;j++)if(!(fabs(z[j])<=cap[j]))return LSX_SDM512_INTERNAL;
    memcpy(next->z,z,sizeof z);next->history=((next->history<<1)|bit)&UINT32_C(0xfffffff);
    decisions[i]=bit?1:-1;next->samples++;
  }
  return LSX_SDM512_OK;
}
#ifdef SDM512_AVX512
/* Whether all 96 inputs are in the admitted range; no for a NaN. */
static int admitted(const double *x)
{
  const __m128d sign=_mm_set1_pd(-0.),half=_mm_set1_pd(.5);
  __m128d bad=_mm_setzero_pd();
  for(unsigned i=0;i<96;i+=4){
    bad=_mm_or_pd(bad,_mm_cmpnle_pd(_mm_andnot_pd(sign,_mm_loadu_pd(x+i)),half));
    bad=_mm_or_pd(bad,_mm_cmpnle_pd(_mm_andnot_pd(sign,_mm_loadu_pd(x+i+2)),half));
  }
  return !_mm_movemask_pd(bad);
}
/* Decisions to +1 and -1, bit 0 first. */
static void expand(const uint64_t chosen[2],int8_t *out)
{
  const __m128i bit=_mm_set1_epi64x((long long)UINT64_C(0x8040201008040201));
  for(unsigned i=0;i<96;i+=16){
    const uint64_t v=chosen[i/64]>>(i%64),one=UINT64_C(0x0101010101010101);
    const __m128i b=_mm_set_epi64x((long long)((v>>8&255u)*one),(long long)((v&255u)*one));
    const __m128i on=_mm_cmpeq_epi8(_mm_and_si128(b,bit),bit);
    _mm_storeu_si128((__m128i *)(void *)(out+i),_mm_sub_epi8(_mm_and_si128(on,_mm_set1_epi8(2)),_mm_set1_epi8(1)));
  }
}
/* Plan full blocks of one or two streams together. The planner returns the
 * state after its own decisions, which is what the commit recurrence gives.
 * Returns 0 with nothing changed if process() must do the blocks. */
static int process_lanes(lsx_sdm512 *const p[2],unsigned channels)
{
  lsx_sdm512_state next[2],*state[2]={next,next+1};
  const double *input[2]={p[0]->input,p[channels-1]->input};
  uint64_t chosen[2][2],nodes[2];
  unsigned c;
  if(!fp_ok())return 0;
  for(c=0;c<channels;c++){
    if(!p[c]->lanes||p[c]->state.samples>UINT64_MAX-96||!admitted(p[c]->input))return 0;
    next[c]=p[c]->state;
  }
  if(lsx_sdm512_lanes_plan(channels,state,input,chosen,nodes)!=(1u<<channels)-1)return 0;
  for(c=0;c<channels;c++)if(nodes[c]>UINT64_MAX-p[c]->nodes)return 0;
  for(c=0;c<channels;c++){
    lsx_sdm512 *s=p[c];
    s->nodes+=nodes[c];s->failed_depth=0;s->state=next[c];
    expand(chosen[c],s->output);
    s->input_n=0;s->output_pos=0;s->output_n=96;
  }
  return 1;
}
#endif
static int process(lsx_sdm512 *p,size_t real)
{
#ifdef SDM512_AVX512
  lsx_sdm512 *const one[2]={p,p};
  if(real==96&&p->lanes&&process_lanes(one,1))return LSX_SDM512_OK;
#endif
  lsx_sdm512_state next=p->state;
  int8_t decisions[96];uint64_t chosen[2]={0},nodes=0;
  if(!fp_ok())return p->status=LSX_SDM512_FP;
  if(real>UINT64_MAX-next.samples||next.samples>UINT64_MAX-96)return p->status=LSX_SDM512_ARGUMENT;
  for(size_t i=0;i<96;i++)if(!(fabs(p->input[i])<=.5))return p->status=LSX_SDM512_INPUT;
  p->failed_depth=0;
  int rc=p->plan(&next,p->input,chosen,&nodes,&p->failed_depth);
  if(nodes>UINT64_MAX-p->nodes)return p->status=LSX_SDM512_ARGUMENT;
  p->nodes+=nodes;
  if(rc)return p->status=rc;
  rc=p->commit(&next,p->input,chosen,real,decisions);
  if(rc)return p->status=rc;
  p->state=next;memcpy(p->output,decisions,real);p->input_n=0;p->output_pos=0;p->output_n=real;
  return LSX_SDM512_OK;
}
size_t lsx_sdm512_space(const lsx_sdm512 *p)
{return p&&p->plan&&!p->status&&!p->ended&&p->output_pos==p->output_n?96-p->input_n:0;}
int lsx_sdm512_push(lsx_sdm512 *p,const double *x,size_t n)
{
  if(!p)return LSX_SDM512_ARGUMENT;
  if(p->status)return p->status;
  if(!p->plan||p->ended||n>lsx_sdm512_space(p)||(!x&&n))return p->status=LSX_SDM512_ARGUMENT;
  if(n)memcpy(p->input+p->input_n,x,n*sizeof *x);
  p->input_n+=n;
  return p->input_n==96?process(p,96):LSX_SDM512_OK;
}
void lsx_sdm512_push_pair(lsx_sdm512 *l,lsx_sdm512 *r,const double *x,const double *y,size_t n)
{
#ifdef SDM512_AVX512
  if(l->lanes&&r->lanes&&!l->status&&!r->status&&l->input_n==r->input_n&&
      n==96-l->input_n&&n==lsx_sdm512_space(l)&&n==lsx_sdm512_space(r)){
    lsx_sdm512 *const p[2]={l,r};
    memcpy(l->input+l->input_n,x,n*sizeof *x);memcpy(r->input+r->input_n,y,n*sizeof *y);
    if(process_lanes(p,2))return;
  }
#endif
  lsx_sdm512_push(l,x,n);lsx_sdm512_push(r,y,n);
}
int lsx_sdm512_end(lsx_sdm512 *p)
{
  if(!p)return LSX_SDM512_ARGUMENT;
  if(p->status)return p->status;
  if(p->ended)return LSX_SDM512_OK;
  if(!p->plan)return p->status=LSX_SDM512_ARGUMENT;
  if(p->input_n){
    if(p->output_pos!=p->output_n)return p->status=LSX_SDM512_INTERNAL;
    size_t n=p->input_n;
    for(size_t i=n;i<96;i++)p->input[i]=0.;
    int rc=process(p,n);if(rc)return rc;
  }
  p->ended=1;return LSX_SDM512_OK;
}
int lsx_sdm512_read(lsx_sdm512 *p,int8_t *out,size_t *n)
{
  if(!n)return LSX_SDM512_ARGUMENT;
  size_t cap=*n;*n=0;
  if(!p||(!out&&cap))return LSX_SDM512_ARGUMENT;
  if(p->status)return p->status;
  size_t got=p->output_n-p->output_pos;if(got>cap)got=cap;
  if(got)memcpy(out,p->output+p->output_pos,got);
  p->output_pos+=got;*n=got;return LSX_SDM512_OK;
}
int lsx_sdm512_done(const lsx_sdm512 *p)
{return p&&p->ended&&!p->status&&p->output_pos==p->output_n;}
