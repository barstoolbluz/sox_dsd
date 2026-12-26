#include <stdio.h>
#include <inttypes.h>
#include "rate-dry.c"
/* Source sizing projection only; no DSP or timing. The exact ratios
 * are reduced at every stage to distinguish nonzero phase-clock drift
 * from long-double reporting error. */
typedef __uint128_t wide;
static uint64_t gcd(uint64_t a,uint64_t b){while(b){uint64_t r=a%b;a=b;b=r;}return a;}
static void mul(uint64_t *n,uint64_t *d,uint64_t a,uint64_t b){uint64_t z=gcd(a,*d);a/=z;*d/=z;z=gcd(b,*n);b/=z;*n/=z;if((wide)*n*a>UINT64_MAX || (wide)*d*b>UINT64_MAX)abort();*n*=a;*d*=b;}
int main(void){
  uint32_t rates[]={4001,44101,48001,88201,1000,11025,UINT32_MAX};
  for(unsigned j=0;j<sizeof(rates)/sizeof(*rates);++j){
    uint32_t in=rates[j],out=88200;rate_t p={0};rate_shared_t shared={0};
    if(rate_init(&p,&shared,in,out,180./(20.*log10(2.))-1.,50.,95.,100.,rolloff_none,sox_false,sox_false,-1,400,sox_false,sox_true,0,1)!=SOX_SUCCESS)return 1;
    uint64_t n=1,d=1;
    for(int k=0;k<p.num_stages;++k){
      stage_t *s=&p.stages[k];
      if(s->fn==dft_stage_fn){uint64_t M=s->step.parts.integer>0?s->step.parts.integer:UINT64_C(1)<<-s->step.parts.integer;mul(&n,&d,s->L,M);}
      else{
        int half=0,rat=0;
        for(size_t i=0;i<array_length(half_firs);++i)if(s->fn==half_firs[i].fn)half=1;
        for(size_t i=0;i<array_length(poly_firs);++i)if(s->fn==poly_firs[i].interp[0].fn)rat=1;
        if(half)mul(&n,&d,1,2);else if(rat)mul(&n,&d,s->L,s->step.parts.integer);
        else mul(&n,&d,(uint64_t)s->L<<32,s->step.all);
      }
    }
    wide a=(wide)n*in,b=(wide)d*out;
    printf("%u ratio %"PRIu64"/%"PRIu64" nominal %u/%u drift_sign=%d\n",in,n,d,out,in,a>b?1:a<b?-1:0);
  }
}
