/* Idle-edge contract (ported from R7 P40B): no timing, no music. Actual
 * private frontend, independently generated packed bits, checked
 * schedule/count and exact per-word output. "baseline" prints the words of
 * any build (SoX DSD 1.1.3 included); "candidate" also checks that an exact
 * balanced idle stream decodes to zero and that the continuation equals an
 * explicitly materialized idle extension. verify_p40_edges.py compares the
 * two receipts. Every FIR tier is run, the lut tier included. */
#include "dsd_decode.h"
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do {if (!(x)) {fprintf(stderr,"P40 line %d: %s\n",__LINE__,#x);exit(1);}}while(0)
static uint32_t const hz[]={2822400,5644800,11289600,22579200,45158400};
static const char *const kernels[]={"scalar","sse2","avx1","avx2","avx512","lut"};
static unsigned ones(unsigned x){unsigned k=0;for(;x;x>>=1)k+=x&1;return k;}
static unsigned bit(size_t i,unsigned byte){return (byte>>(i%8))&1;}
static unsigned pseudo(size_t i,unsigned c){
  uint32_t x=(uint32_t)i*UINT32_C(1664525)+(c+1)*UINT32_C(1013904223);
  x^=x>>13;x*=UINT32_C(2246822519);return (x>>19)&1;
}
static void generate(sox_sample_t *v,size_t n,unsigned ch,unsigned byte,int mixed)
{
  int err=0;
  size_t i;unsigned c;
  for(i=0;i<n;i++)for(c=0;c<ch;c++){
    unsigned b;
    if(!mixed)b=bit(i+c,byte);
    else if(c==1 && i<64)b=bit(i,0x4b);
    else if(c==2 && n-i<=64)b=bit(i,0x69);
    else if(c==3)b=bit(i,0x96);
    else if(c==4)b=bit(i,0x07); /* unbalanced periodic input is not idle */
    else if(c==5){
      /* Nonmusical deterministic first-order SDM of a DC-offset triangle.
       * Exercise real nonzero signal, not only pseudo-random bit sequences. */
      int q=(int)(i%1319);
      int x=(q<659?q:1318-q)-200;
      err+=x;
      b=err>=0;
      err-=b?1024:-1024;
    }else b=pseudo(i,c);
    v[i*ch+c]=b?SOX_SAMPLE_MAX:-SOX_SAMPLE_MAX;
  }
}
static int edge(const sox_sample_t *v,size_t n,unsigned ch,unsigned c,int end)
{
  size_t i,start;
  unsigned count=0;
  if(n<64)return 0;
  start=end?n-64:0;
  for(i=0;i<8;i++)count+=v[(start+i)*ch+c]==SOX_SAMPLE_MAX;
  if(count!=4)return 0;
  for(i=8;i<64;i++)if(v[(start+i)*ch+c]!=v[(start+i%8)*ch+c])return 0;
  return 1;
}
static double *run(uint32_t rate,int profile,const char *kernel,const sox_sample_t *v,
    size_t n,unsigned ch,int schedule,lsx_dsd_reconstruction_info *meta)
{
  lsx_dsd_reconstruction *ctx=NULL;
  sox_dsd_packed_block_t b;
  size_t used=0,made=0,total,iter=0,bytes=(n+10)/8*ch;
  unsigned char *packed=calloc(bytes?bytes:1,1);
  double *out;
  CHECK(packed);
  CHECK(lsx_dsd_reconstruction_create_kernel(rate,(lsx_dsd_decode)profile,ch,kernel,&ctx)==SOX_DSD_OK);
  CHECK(lsx_dsd_reconstruction_info_get(ctx,meta)==SOX_DSD_OK);
  total=n/meta->factor+(n%meta->factor!=0);
  out=calloc((total+1)*ch,sizeof(*out));CHECK(out);
  sox_dsd_packed_block_init(&b);
  b.data=packed;b.bytes=bytes;b.frames=n;b.channels=ch;b.channel_stride=1;
  b.byte_stride=ch;b.bit_offset=3;b.last_valid_bits=(n+2)%8+1;
  b.bit_order=schedule==2?SOX_DSD_PACKED_LSB:SOX_DSD_PACKED_MSB;
  for(size_t i=0;i<n;i++)for(unsigned c=0;c<ch;c++)if(v[i*ch+c]==SOX_SAMPLE_MAX){
    size_t at=i+3,bit_at=at%8;
    packed[at/8*ch+c]|=(unsigned char)(1u<<(schedule==2?bit_at:7-bit_at));
  }
  {size_t in=n,cap=0;
    CHECK(lsx_dsd_reconstruction_process(ctx,v,&in,out,&cap)==SOX_DSD_NEED_OUTPUT);
    CHECK(!in&&!cap);
  }
  while(used<n){
    size_t in=n-used,cap=total+1-made;
    sox_dsd_status_t st;
    if(schedule){size_t a=1+(iter*17)%97; if(in>a)in=a; if(cap>1+iter%5)cap=1+iter%5;}
    if(schedule>=2 && (schedule!=4||iter%2))
      st=lsx_dsd_reconstruction_process_packed(ctx,&b,used,&in,out+made*ch,&cap);
    else st=lsx_dsd_reconstruction_process(ctx,v+used*ch,&in,out+made*ch,&cap);
    CHECK(st==SOX_DSD_NEED_INPUT||st==SOX_DSD_NEED_OUTPUT);
    CHECK(in||cap);CHECK(in<=n-used&&cap<=total-made);
    used+=in;made+=cap;iter++;
  }
  {size_t cap=0;CHECK(lsx_dsd_reconstruction_finish(ctx,out+made*ch,&cap)==SOX_DSD_NEED_OUTPUT);CHECK(!cap);}
  do{
    size_t cap=schedule?1:total+1-made;
    sox_dsd_status_t st=lsx_dsd_reconstruction_finish(ctx,out+made*ch,&cap);
    CHECK(cap<=total-made);made+=cap;
    if(st==SOX_DSD_DONE)break;
    CHECK(st==SOX_DSD_NEED_OUTPUT&&cap);
  }while(1);
  CHECK(made==total);
  {size_t cap=1;CHECK(lsx_dsd_reconstruction_finish(ctx,out+made*ch,&cap)==SOX_DSD_DONE&&!cap);}
  for(size_t i=0;i<made*ch;i++)CHECK(isfinite(out[i]));
  lsx_dsd_reconstruction_destroy(ctx);free(packed);return out;
}
static unsigned long cases,words;
static void test(uint32_t rate,int profile,const char *kernel,size_t n,unsigned ch,
    unsigned byte,int mixed,int candidate)
{
  sox_sample_t *v=malloc((n?n:1)*ch*sizeof(*v));
  lsx_dsd_reconstruction_info m,t;
  size_t total; double *a;CHECK(v);generate(v,n,ch,byte,mixed);
  a=run(rate,profile,kernel,v,n,ch,0,&m);total=n/m.factor+(n%m.factor!=0);
  for(int s=1;s<=4;s++){
    double *b=run(rate,profile,kernel,v,n,ch,s,&t);
    CHECK(m.factor==t.factor&&m.delay_native_frames==t.delay_native_frames);
    CHECK(!memcmp(a,b,total*ch*sizeof(*a)));free(b);
  }
  for(unsigned c=0;c<ch;c++){
    int left=edge(v,n,ch,c,0),right=edge(v,n,ch,c,1);
    printf("%u\t%d\t%s\t%zu\t%u\t%02x\t%d\t%u\t%u\t%llu\t%d\t%d",
      rate,profile,kernel,n,ch,byte,mixed,c,m.factor,
      (unsigned long long)m.delay_native_frames,left,right);
    for(size_t i=0;i<total;i++){
      double x=a[i*ch+c];
      if(candidate&&!mixed&&n>=64&&ones(byte)==4)CHECK(fabs(x)<=1e-12);
      printf("\t%a",x);words++;
    }
    putchar('\n');
  }
  cases++;free(v);free(a);
}
/* Independent reference stream: materialize pre/post idle bits as actual
 * samples, then crop at exact intermediate indices. The compared window
 * lies outside the extended stream's own boundary support. This is NOT
 * a comparison to a masked/zeroed output and includes real nonzero PCM.
 * An idle edge must cover the whole filter support (the warm-up length,
 * at most 9088 decisions), so the stream starts and ends with that many
 * idle decisions around 12001 signal decisions. */
static void extension_oracle(uint32_t rate,int profile,const char *kernel)
{
  const size_t idle=9088,n=12001+2*idle;
  lsx_dsd_reconstruction_info m,t;
  sox_sample_t *v=malloc(n*sizeof(*v)),*e;
  double *a,*b;
  size_t pad,total;
  int err=0;
  double peak=0;
  CHECK(v);
  for(size_t i=0;i<n;i++){
    unsigned q;
    if(i<idle)q=bit(i,0x4b);
    else if(n-i<=idle)q=bit(i,0x69);
    else{
      int x=(int)(i%1531)-765;
      err+=x;q=err>=0;err-=q?1024:-1024;
    }
    v[i]=q?SOX_SAMPLE_MAX:-SOX_SAMPLE_MAX;
  }
  CHECK(edge(v,n,1,0,0)&&edge(v,n,1,0,1));
  a=run(rate,profile,kernel,v,n,1,0,&m);
  pad=(size_t)((2*m.delay_native_frames+m.factor-1)/m.factor*m.factor);
  e=malloc((n+2*pad)*sizeof(*e));CHECK(e);
  for(size_t i=0;i<pad;i++)e[i]=v[i%8];
  memcpy(e+pad,v,n*sizeof(*v));
  for(size_t i=0;i<pad;i++)e[pad+n+i]=v[n-8+i%8];
  b=run(rate,profile,kernel,e,n+2*pad,1,3,&t);
  total=(n+m.factor-1)/m.factor;
  if(strcmp(kernel,"lut"))CHECK(!memcmp(a,b+pad/m.factor,total*sizeof(*a)));
  else{
    /* The lut tier evaluates windows that reach a continuation directly
     * and interior windows through its tables: the same operator in a
     * different summation order, so equal to rounding level only (the
     * lut test allows 1e-12 at the public decoder). */
    double d=0;
    for(size_t i=0;i<total;i++)if(fabs(a[i]-b[pad/m.factor+i])>d)d=fabs(a[i]-b[pad/m.factor+i]);
    CHECK(d<=1e-12);
  }
  for(size_t i=0;i<total;i++)if(fabs(a[i])>peak)peak=fabs(a[i]);
  CHECK(peak>.1);
  fprintf(stderr,"PASS explicit extension %u %d %s words=%zu peak=%.9g\n",rate,profile,kernel,total,peak);
  free(a);free(b);free(e);free(v);
}

int main(int argc,char **argv)
{
  int candidate=argc==2&&!strcmp(argv[1],"candidate");
  static const size_t lengths[]={0,1,7,8,15,16,31,32,63,64,65,71,79,128,257,5099,12001};
  CHECK(argc==2&&(candidate||!strcmp(argv[1],"baseline")));
  for(unsigned r=0;r<sizeof(hz)/sizeof(hz[0]);r++)for(int p=0;p<2;p++){
    for(unsigned k=0;k<sizeof(kernels)/sizeof(kernels[0]);k++){
      lsx_dsd_reconstruction *ctx=NULL;
      sox_dsd_status_t st=lsx_dsd_reconstruction_create_kernel(hz[r],(lsx_dsd_decode)p,1,kernels[k],&ctx);
      if(st==SOX_DSD_UNSUPPORTED){fprintf(stderr,"UNSUPPORTED %u %d %s\n",hz[r],p,kernels[k]);continue;}
      CHECK(st==SOX_DSD_OK);lsx_dsd_reconstruction_destroy(ctx);
      if(candidate)extension_oracle(hz[r],p,kernels[k]);
      if(!k){
        for(unsigned b=0;b<256;b++)if(ones(b)==4){
          test(hz[r],p,kernels[k],65,1,b,0,candidate);
          test(hz[r],p,kernels[k],257,1,b,0,candidate);
        }
      }
      for(unsigned l=0;l<sizeof(lengths)/sizeof(lengths[0]);l++){
        test(hz[r],p,kernels[k],lengths[l],2,0x4b,0,candidate);
        test(hz[r],p,kernels[k],lengths[l],6,0,1,candidate);
      }
    }
  }
  fprintf(stderr,"PASS %lu cases, %lu words, 5 schedules each\n",cases,words);
  return 0;
}
