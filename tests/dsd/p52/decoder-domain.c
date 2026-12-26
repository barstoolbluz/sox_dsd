/* Unpaced decoder SRC domain; dry planner and interval resource bound.
 * Stage-local inequalities inherited from P51, with a distinct final FIFO
 * bound for the native-count adapter. No native campaign or sample runs. */
#include <stdio.h>
#include <inttypes.h>
#include "rate-dry.c"
#define C(x) do { if (!(x)) {fprintf(stderr,"FAIL %u -> %u min %u line %d: %s\n",in,out,minimum,__LINE__,#x);return 2;} } while(0)
typedef __uint128_t wide;
static uint64_t cdiv(wide n,uint64_t d) {wide q=n/d+(n%d!=0);if(q>UINT64_MAX)abort();return q;}
static uint64_t max64(uint64_t a,uint64_t b){return a>b?a:b;}
static uint64_t gcd(uint64_t a,uint64_t b){while(b){uint64_t t=a%b;a=b;b=t;}return a;}
static void times(uint64_t *a,uint64_t *b,uint64_t c,uint64_t d)
{uint64_t k=gcd(*a,d);*a/=k;d/=k;k=gcd(*b,c);*b/=k;c/=k; if(c>UINT64_MAX / *a || d>UINT64_MAX / *b)abort();*a*=c;*b*=d;}
static uint64_t max_peak,max_final,max_raw,max_meta,max_coef,max_fifo,max_temporary,max_dft;
static unsigned cases;
static int one(uint32_t in,uint32_t out,unsigned lanes)
{
  unsigned minimum=8;
  rate_t plan={0};rate_shared_t shared={0};
  dry_poly_bytes=0;dry_poly_taps=0;
  sox_globals.log2_dft_min_size=8;
  if(in==out){cases+=9;return 0;}
  C(rate_init(&plan,&shared,in,out,180./(20.*log10(2.))-1.,50.,95.,100.,rolloff_none,sox_false,sox_false,-1,400,sox_false,sox_true,0,1)==SOX_SUCCESS);
  C(plan.num_stages>0 && plan.num_stages<=19);
  for(unsigned m=0;m<9;++m) {
    minimum=8+m;sox_globals.log2_dft_min_size=minimum;
    for(int j=0;j<2;++j)if(shared.dft_filter[j].num_taps)
      shared.dft_filter[j].dft_length=lsx_set_dft_length(shared.dft_filter[j].num_taps);
    uint64_t B=128,Q=128,bias=0,interval=0,gainN=1,gainD=1,H[20]={0},coef=dry_poly_bytes,raw=(uint64_t)dry_poly_taps*8;
    for(int i=0;i<plan.num_stages;++i) {
      stage_t *s=&plan.stages[i];uint64_t gN=0,gD=0,e=0,R=0,b=0,q=0;
      if(s->fn==dft_stage_fn) {
        dft_filter_t *f=&shared.dft_filter[s->dft_filter_num];uint64_t D=f->dft_length,M=s->step.parts.integer>0?s->step.parts.integer:UINT64_C(1)<<-s->step.parts.integer,L=s->L,K=D-f->num_taps+1;
        C(D>0 && D<=INT_MAX && f->num_taps<=D && L>0 && M>0 && K>=max64(L,M));
        C(s->remL>=0 && (uint64_t)s->remL<L && s->remM>=0 && (uint64_t)s->remM<M);
        C(s->step.parts.integer>0 || (D%M==0 && K%M==0 && s->remM==0));
        if(!(L&(L-1)))C(D%L==0 && K%L==0 && s->remL==0 && D/L>=2);
        gN=L;gD=M;e=cdiv(L+M-2,M);
        R=max64(s->preload,cdiv(D,L)-1);
        max_dft=max64(max_dft,D);coef+=D*8;raw=max64(raw,f->num_taps*8);
        uint64_t I=R+B,loops=I/(K/L);
        b=loops*cdiv(K,M);uint64_t upper=cdiv((wide)I*L,M)+e;b=b<upper?b:upper;
        q=loops?b+D:0;
      } else {
        int half=0,rat=0;
        for(size_t j=0;j<array_length(half_firs);++j)if(s->fn==half_firs[j].fn)half=1;
        for(size_t j=0;j<array_length(poly_firs);++j)if(s->fn==poly_firs[j].interp[0].fn)rat=1;
        if(half){gN=1;gD=2;R=max64(s->preload,s->pre_post);b=q=cdiv(R+B-s->pre_post,2);}
        else {
          if(rat){gN=s->L;gD=s->step.parts.integer;}
          else if(s->exact_den){gN=s->exact_den;gD=s->exact_num;}
          else {gN=(uint64_t)s->L<<32;gD=s->step.all;}
          C(gN && gD && s->pre_post>=cdiv(gD,gN)-1);
          R=max64(s->preload,s->pre_post);uint64_t X=R+B-s->pre_post;
          b=cdiv((wide)X*gN,gD)+1;q=b+1;e=cdiv(gN,gD);
          C(X<INT_MAX && b<INT_MAX && q<INT_MAX);
        }
      }
      H[i]=R+Q;times(&gainN,&gainD,gN,gD);
      bias=cdiv((wide)(bias+s->preload)*gN,gD)+e;
      interval=cdiv((wide)(interval+R)*gN,gD)+e;
      B=b;Q=q;
    }
    C((wide)gainN*in==(wide)gainD*out);
    C(cdiv(gainN,gainD)+2<64);
    uint64_t lo=in<out?in:out,step=in/gcd(in,out);
    uint64_t P=cdiv(cdiv(400ull*in,lo),step)*step;
    /* At a nonsaturated empty-queue push, delivered reaches the rounded
     * accepted count or empties the FIFO. At a nonempty-queue push, the
     * adapter has already reached the native target. The padded front
     * can lead that target by at most 2P+1 intermediate frames.
     * A run of full 64-output pushes drains faster than gain; bound its
     * transient production by the interval recurrence. Finish pads only
     * with an empty final FIFO. Q includes a single stage's reserve. */
    H[plan.num_stages]=cdiv((wide)(2*P+2)*gainN,gainD)+bias+interval+Q+2;
    uint64_t meta=sizeof(lsx_rate_f64_t)+(plan.num_stages+1)*sizeof(stage_t);
    uint64_t sum=0,largest=0;
    for(int i=0;i<=plan.num_stages;++i) {
      uint64_t cap=16384,need=8*H[i]+16384;
      C(need<INT_MAX);
      while(cap<need)cap*=2;
      sum+=cap;largest=max64(largest,cap);
    }
    /* Decoder creates independent coefficient banks for every lane.
     * Single-threaded front and SRC; allow one old realloc allocation. */
    max_peak=max64(max_peak,lanes*(sum+meta+coef)+largest+raw);
    max_final=max64(max_final,H[plan.num_stages]);
    max_raw=max64(max_raw,raw);max_meta=max64(max_meta,meta);
    max_coef=max64(max_coef,coef);max_fifo=max64(max_fifo,sum);
    max_temporary=max64(max_temporary,largest);
    ++cases;
  }
  return 0;
}
int main(void)
{
  const unsigned inputs[]={88200,176400,352800,705600,1411200};
  const unsigned outputs[]={44100,48000,88200,96000,176400,192000,352800,384000,705600,1411200};
  for(unsigned i=0;i<sizeof(inputs)/sizeof(*inputs);++i)
    for(unsigned j=0;j<sizeof(outputs)/sizeof(*outputs);++j)
      if(one(inputs[i],outputs[j],64)) return 2;
  /* P51 cache bound, valid for a fresh job or cache previously bounded
   * by this domain; all three arrays' old/new allocations included. */
  max_peak+=20*max_dft;
  printf("plans=%u peak=%"PRIu64" final_frames=%"PRIu64" raw=%"PRIu64" meta=%"PRIu64" coef=%"PRIu64" fifo=%"PRIu64" realloc=%"PRIu64" dft=%"PRIu64"\n",cases,max_peak,max_final,max_raw,max_meta,max_coef,max_fifo,max_temporary,max_dft);
  return cases==450?0:2;
}
