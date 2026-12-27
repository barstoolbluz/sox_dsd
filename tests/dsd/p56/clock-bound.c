/* Exact stage-gain projection from unchanged historical rate.c.
 * A 24-hour drift reserve is at most 64 working frames per lane;
 * no coefficient materialization or audio processing. */
#include <stdio.h>
#include <inttypes.h>
#include "rate-dry.c"
typedef __uint128_t wide;
static uint64_t gcd(uint64_t a,uint64_t b){while(b){uint64_t r=a%b;a=b;b=r;}return a;}
static void mul(uint64_t *n,uint64_t *d,uint64_t a,uint64_t b){uint64_t z=gcd(a,*d);a/=z;*d/=z;z=gcd(b,*n);b/=z;*n/=z;if((wide)*n*a>UINT64_MAX || (wide)*d*b>UINT64_MAX)abort();*n*=a;*d*=b;}
static int one(uint32_t in,uint32_t out,uint64_t *peak,uint64_t *neg,uint32_t *at,uint32_t *nat)
{
 if(in==out)return 0;
 rate_t p={0};rate_shared_t shared={0};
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
 wide delta=(a>b?a-b:b-a)*86400;
 uint64_t worst=delta/d+(delta%d!=0);
 uint32_t f=in;while(!(f&1))f>>=1;
 if((f==11025 || f==375) && worst){fprintf(stderr,"family nonexact %u -> %u drift=%"PRIu64"\n",in,out,worst);return 1;}
 if(a>b && worst>*peak){*peak=worst;*at=in;}
 if(a<b && worst>*neg){*neg=worst;*nat=in;}
 return 0;
}
int main(int argc,char **argv){
 if(argc!=2 && argc!=3)return 2;
 sox_globals.log2_dft_min_size=8;uint32_t out=atoi(argv[1]),at=0,nat=0;uint64_t peak=0,neg=0;
 if(argc==3){
   if(one((uint32_t)strtoul(argv[2],NULL,10),out,&peak,&neg,&at,&nat))return 1;
   printf("native role %s -> %u positive=%"PRIu64" negative=%"PRIu64"\n",argv[2],out,peak,neg);
   return peak||neg;
 }
 for(uint32_t in=1;in<=out;in++)if(one(in,out,&peak,&neg,&at,&nat))return 1;
 /* Each binary normalization boundary, both sides; highest uint32. */
 for(uint64_t base=out;base<=UINT32_MAX;base*=2){
   for(int shift=-1;shift<=1;shift++){
     uint64_t v=base+shift;if(v<=UINT32_MAX && v>0 && one(v,out,&peak,&neg,&at,&nat))return 1;
     v=base+base/2+shift;if(v<=UINT32_MAX && v>0 && one(v,out,&peak,&neg,&at,&nat))return 1;
   }
 }
 if(one(UINT32_MAX,out,&peak,&neg,&at,&nat))return 1;
 for(uint64_t f=375;f<=UINT32_MAX;f*=2)if(one(f,out,&peak,&neg,&at,&nat))return 1;
 for(uint64_t f=11025;f<=UINT32_MAX;f*=2)if(one(f,out,&peak,&neg,&at,&nat))return 1;
 printf("working=%u 24h positive=%"PRIu64" at=%u negative=%"PRIu64" at=%u\n",out,peak,at,neg,nat);
 return peak>64 || neg>64;
}
