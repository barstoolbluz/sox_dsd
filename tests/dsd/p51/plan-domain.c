/* Exact rate.c descriptor arithmetic, projected by extract-sizing.py.
 * No coefficient materialization, FIFO/DSP processing, or timed campaign.
 * Integer conservative stage recurrence is an independent test witness. */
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
typedef struct {uint64_t total,peak,stereo,meta,coef,raw,maxd,maxpoly,maxstage,maxpad;uint32_t arg;uint64_t count;} record;
static void update(record *r,uint64_t total,uint64_t peak,uint64_t stereo,uint64_t meta,uint64_t coef,uint64_t raw,uint64_t D,uint64_t poly,uint64_t stages,uint64_t pad,uint32_t in)
{if(peak>r->peak){r->peak=peak;r->arg=in;}r->total=max64(r->total,total);r->stereo=max64(r->stereo,stereo);r->meta=max64(r->meta,meta);r->coef=max64(r->coef,coef);r->raw=max64(r->raw,raw);r->maxd=max64(r->maxd,D);r->maxpoly=max64(r->maxpoly,poly);r->maxstage=max64(r->maxstage,stages);r->maxpad=max64(r->maxpad,pad);++r->count;}
static int one(uint32_t in,uint32_t out,record r[9],unsigned lanes)
{
  unsigned minimum=8;
  rate_t plan={0};rate_shared_t shared={0};
  dry_poly_bytes=0;dry_poly_taps=0;
  sox_globals.log2_dft_min_size=8;
  if(in==out){for(int m=0;m<9;++m){if(getenv("P51_COMPARE"))fprintf(stderr,"%d\tctx\t%u\t%u\t0\t65536\n",8+m,in,out);update(r+m,lanes*sizeof(lsx_rate_f64_t),lanes*sizeof(lsx_rate_f64_t),2*sizeof(lsx_rate_f64_t),sizeof(lsx_rate_f64_t),0,0,0,0,0,65536,in);}return 0;}
  C(rate_init(&plan,&shared,in,out,180./(20.*log10(2.))-1.,50.,95.,100.,rolloff_none,sox_false,sox_false,-1,400,sox_false,sox_true,1,1)==SOX_SUCCESS);
  C(plan.num_stages>0 && plan.num_stages<=19);
  for(unsigned m=0;m<9;++m) {
    minimum=8+m;sox_globals.log2_dft_min_size=minimum;
    for(int j=0;j<2;++j)if(shared.dft_filter[j].num_taps)
      shared.dft_filter[j].dft_length=lsx_set_dft_length(shared.dft_filter[j].num_taps);
    uint64_t B=128,Q=128,bias=0,gainN=1,gainD=1,H[20]={0},coef=dry_poly_bytes,raw=(uint64_t)dry_poly_taps*8,maxd=0, pad=0;
    C(rate_f64_padding_limit(&plan,&pad));
    if(getenv("P51_COMPARE"))fprintf(stderr,"%u\tctx\t%u\t%u\t%d\t%"PRIu64"\n",minimum,in,out,plan.num_stages,pad);
    if(getenv("P51_COMPARE"))for(int i=0;i<plan.num_stages;++i){
      stage_t *s=&plan.stages[i];int dft=s->fn==dft_stage_fn,half=0,rat=0;
      for(size_t j=0;j<array_length(half_firs);++j)if(s->fn==half_firs[j].fn)half=1;
      for(size_t j=0;j<array_length(poly_firs);++j)if(s->fn==poly_firs[j].interp[0].fn)rat=1;
      dft_filter_t*f=dft?&shared.dft_filter[s->dft_filter_num]:NULL;
      fprintf(stderr,"%u\tstage\t%u\t%u\t%d\t%s\t%d\t%d\t%"PRIu64"\t%"PRIu64"\t%"PRId64"\t%zu\t%zu\t%zu\t%zu\t%d\t%d\n",
        minimum,in,out,i,dft?"dft":half?"half":rat?"rational":s->exact_den?"exact":"fixed",s->L,s->step.parts.integer,s->exact_num,s->exact_den,s->step.all,s->preload,s->pre_post,(size_t)(f?f->dft_length:0),(size_t)(f?f->num_taps:0),s->remL,s->remM);
    }
    int deferred=0;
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
        coef+=D*8;raw=max64(raw,f->num_taps*8);maxd=max64(maxd,D);
        if(i==plan.num_stages-1 && (uint64_t)out>64*(uint64_t)in) {
          /* deliberately round upward at each stage, including the half-frame */
          R=max64(R,s->preload+bias+cdiv((wide)(e+1)*M,L));
          H[i]=R+Q;H[i+1]=D;deferred=1;times(&gainN,&gainD,gN,gD);break;
        }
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
      bias=cdiv((wide)(bias+s->preload)*gN,gD)+e;B=b;Q=q;
    }
    C((wide)gainN*in==(wide)gainD*out);
    if(!deferred)H[plan.num_stages]=bias+1+Q;
    uint64_t meta=sizeof(lsx_rate_f64_t)+(plan.num_stages+1)*sizeof(stage_t)+sizeof(size_t),sum=0,largest=0,restored=0,restored_max=0;
    for(int i=0;i<=plan.num_stages;++i) {
      uint64_t z=16*H[i]+32768;
      if(deferred && i==plan.num_stages)z=max64(16384,16*H[i]);
      restored+=z;restored_max=max64(restored_max,z);
      uint64_t cap=16384,need=8*H[i]+16384;
      if(deferred && i==plan.num_stages)need=8*H[i];
      while(cap<need)cap*=2;
      sum+=cap;largest=max64(largest,cap);
    }
    /* Ordinary encoder is serial per channel. Only experimental stereo
     * can have concurrent live reallocations and restored capacity. */
    uint64_t steady=lanes*(sum+meta)+coef,peak=steady+largest;
    uint64_t stereo=2*(restored+meta+restored_max)+coef;
    update(r+m,steady,peak,stereo,meta,coef,raw,maxd,dry_poly_bytes,plan.num_stages,pad,in);
    /* Raw ordered receipt for each plan/minimum: stream to gzip outside
     * this probe if requested, no sample processing or timing. */
    if(getenv("P51_RAW"))fprintf(stderr,"%u\t%u\t%u\t%"PRIu64"\t%"PRIu64"\t%"PRIu64"\t%"PRIu64"\t%"PRIu64"\t%"PRIu64"\n",in,out,minimum,steady,peak,stereo,coef,raw,pad);
  }
  return 0;
}
int main(int argc,char **argv)
{
  unsigned lanes=64;uint32_t in=0,out=0,minimum=0;
  C(argc==2 || argc==3);out=(uint32_t)strtoul(argv[1],NULL,10);
  record r[9]={{0}};
  /* Exhaustive small-source domain for each working clock. For downsample
   * clocks the separate analytic envelope must be used, not these results. */
  if(argc==3){in=(uint32_t)strtoul(argv[2],NULL,10);C(in);if(one(in,out,r,lanes))return 2;}
  else for(in=1;in<=out;++in)if(one(in,out,r,lanes))return 2;
  for(unsigned m=0;m<9;++m)printf("%u\t%u\t%"PRIu64"\t%"PRIu64"\t%"PRIu64"\t%"PRIu64"\t%u\t%"PRIu64"\t%"PRIu64"\t%"PRIu64"\t%"PRIu64"\t%"PRIu64"\t%"PRIu64"\t%"PRIu64"\n",out,8+m,r[m].count,r[m].total,r[m].peak,r[m].stereo,r[m].arg,r[m].meta,r[m].coef,r[m].raw,r[m].maxd,r[m].maxpoly,r[m].maxstage,r[m].maxpad);
  return 0;
}
