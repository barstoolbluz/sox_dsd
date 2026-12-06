/* Differential tests against the unmodified frozen research scalar source.
 * Only this test translation unit includes the oracle. Production never does. */
#include "sox_i.h"
#include "dsd_f64.h"
#include "pcmdsd.h"
#include <fenv.h>
#include <math.h>
#include <inttypes.h>
#include <time.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define encode frozen_encode
#define fp_ok frozen_fp_ok
#include "fixtures/sdm1024-oracle/pair_ref.c"
#undef encode
#undef fp_ok
#define CHECK(x) do {if (!(x)) {fprintf(stderr,"line %d: %s\n",__LINE__,#x);return 1;}} while(0)
#define N 512u
static const Config frozen = {
 {0x1.08968dfee69acp+0,0x1.aa257f1817954p-2,0x1.85caca10b4f56p-4,0x1.03a2f5e006c44p-6,0x1.db394203746cdp-10,0x1.56cca6b79cb80p-13,0x1.27025f6877d3ep-17,0x1.b5c1ad6c64fcfp-22},
 {0x1.4b0f69135a8b8p-22,0.,0x1.4a32682450008p-19,0.,0x1.6de316d301b7fp-18,0.,0x1.f15a41d9fc7d1p-18,0.},-0x1.47ae147ae147bp-4,8};
static int eq(const lsx_sdm1024_state *a,const State *b)
{
  return sizeof(*a)==sizeof(*b) && offsetof(lsx_sdm1024_state,coord)==offsetof(State,coord) &&
      !memcmp(a,b,offsetof(State,coord)+sizeof b->coord);
}
static int config_ok(const lsx_sdm1024_config *a)
{return sizeof(*a)==sizeof(frozen) && !memcmp(a,&frozen,offsetof(Config,order)+sizeof frozen.order);}
static State initial(void) {State s={0};s.minpop=29;return s;}
static int bits_equal(const uint8_t *a,const uint8_t *b,size_t n)
{
  if (memcmp(a,b,n/8)) return 0;
  return !(n%8) || !((a[n/8]^b[n/8]) & (0xffu<<(8-n%8)));
}
static uint64_t ns(clockid_t id)
{
  struct timespec ts;if(clock_gettime(id,&ts))abort();
  return (uint64_t)ts.tv_sec*1000000000u+(uint64_t)ts.tv_nsec;
}
/* Independent lanes are evaluated only to the earliest rejection. No state
 * or output beyond that common prefix is compared as a committed result. */
static int compare(lsx_sdm1024 *p,State *r,const double *x,size_t n,unsigned ch,
    int expect_success,uint64_t *cpu,uint64_t *wall)
{
  uint8_t out[2*((N+7)/8)]={0},oracle[2*((N+7)/8)]={0};
  size_t stride=(N+7)/8,k,i,j,good[2]; State before[2];
  uint64_t w=ns(CLOCK_MONOTONIC),c=ns(CLOCK_PROCESS_CPUTIME_ID);
  k=ch==1?lsx_sdm1024_process(p,x,n,out):lsx_sdm1024_process_pair(p,p+1,x,n,out,stride);
  *cpu+=ns(CLOCK_PROCESS_CPUTIME_ID)-c;*wall+=ns(CLOCK_MONOTONIC)-w;
  for(j=0;j<ch;++j){before[j]=r[j];good[j]=frozen_encode(&frozen,&r[j],x+j,n,ch,oracle+j*stride);}
  i=ch==1?good[0]:min(good[0],good[1]);CHECK(k==i);
  for(j=0;j<ch;++j){
    if(good[j]>k){r[j]=before[j];CHECK(frozen_encode(&frozen,&r[j],x+j,k,ch,oracle+j*stride)==k);}
    CHECK(eq(&p[j].state,&r[j]));CHECK(bits_equal(out+j*stride,oracle+j*stride,k));
    if(k%8)CHECK(!(out[j*stride+k/8] & ((1u<<(8-k%8))-1u)));
  }
  CHECK(!expect_success || k==n);
  return 0;
}
static int boundary(void)
{
  lsx_sdm1024 p[2];State r[2];double x[2*N];uint64_t c=0,w=0;
  size_t i,j,k;const size_t lengths[]={0,1,2,7,8,9,27,28,29,63,64,65,257,512};
  for(unsigned ch=1;ch<=2;++ch){
    for(j=0;j<ch;++j){CHECK(!lsx_sdm1024_init(&p[j]));CHECK(config_ok(p[j].config));r[j]=initial();}
    for(i=0;i<2*N;++i)x[i]=.4*sin((double)i*.0003);
    for(i=0;i<sizeof lengths/sizeof *lengths;++i)CHECK(!compare(p,r,x,lengths[i],ch,1,&c,&w));
    for(j=0;j<ch;++j)for(i=0;i<6;++i)for(k=0;k<3;++k){
      const size_t at[]={0,1,7,8,9,31};const double invalid[]={NAN,INFINITY,0x1.0000000000001p-1};
      for(unsigned a=0;a<ch;++a){CHECK(!lsx_sdm1024_init(&p[a]));r[a]=initial();}
      memset(x,0,sizeof x);x[at[i]*ch+j]=invalid[k];CHECK(!compare(p,r,x,40,ch,0,&c,&w));
      CHECK(p[j].state.status==1 && p[j].state.frames==at[i]);
      if(ch==2)CHECK(!p[1-j].state.status && p[1-j].state.frames==at[i]);
    }
    for(j=0;j<ch;++j){CHECK(!lsx_sdm1024_init(&p[j]));r[j]=initial();}
    {const double edge[]={-0.,0.,0x1p-1074,-0x1p-1074,.4995,-.4995,.5,-.5};
      for(i=0;i<2*N;++i)x[i]=edge[i%8];CHECK(!compare(p,r,x,65,ch,1,&c,&w));}
    for(j=0;j<ch;++j)CHECK(!lsx_sdm1024_init(&p[j]));
    CHECK(!fesetround(FE_DOWNWARD));
    i=ch==1?lsx_sdm1024_process(p,x,1,(uint8_t*)x):lsx_sdm1024_process_pair(p,p+1,x,1,(uint8_t*)x,1);
    CHECK(!fesetround(FE_TONEAREST));CHECK(i==0 && p[0].state.status==6 && p[0].state.frames==0);
    if(ch==2)CHECK(p[1].state.status==6 && p[1].state.frames==0);
    CHECK(!lsx_sdm1024_init(p));p[0].state.status=4;
    CHECK(!lsx_sdm1024_process(p,x,1,(uint8_t*)x) && p[0].state.status==4 && !p[0].state.frames);
    CHECK(!lsx_sdm1024_init(p));p[0].state.frames=UINT64_MAX;CHECK(!lsx_sdm1024_process(p,x,1,(uint8_t*)x));CHECK(p[0].state.status==6);
  }
  return 0;
}
typedef struct {State r;sox_sample_t expected[N];size_t n;int failed;} admission;
static void admitted(void *opaque,const double *x,size_t n)
{
  admission *a=opaque;uint8_t out[(N+7)/8];size_t i;
  if(n>N-a->n || frozen_encode(&frozen,&a->r,x,n,1,out)!=n){a->failed=1;return;}
  for(i=0;i<n;++i)a->expected[a->n++]=(out[i/8]&(0x80u>>(i%8)))?SOX_SAMPLE_MAX:-SOX_SAMPLE_MAX;
}
/* Compare the actual post-SRC admission words and output for each channel,
 * including odd channel groups, unequal signals, EOS and arbitrary capacities. */
static int frontend(unsigned ch,unsigned rate,size_t cap)
{
  lsx_dsd_f64_encoder e;admission a[3];double in[23*3];sox_sample_t out[N*3];
  size_t pos=0,i,j,produced=0,loops=0;sox_dsd_status_t rc;
  CHECK(lsx_dsd_f64_encode_init(&e,rate,LSX_SDM1024_HZ,ch,.5,1.,1)==SOX_DSD_OK);
  memset(a,0,sizeof a);
  for(j=0;j<ch;++j){a[j].r=initial();lsx_dsd_f64_encode_observe_admitted(&e,j,admitted,&a[j]);}
  for(i=0;i<23;++i)for(j=0;j<ch;++j)in[i*ch+j]=.2*sin((double)i*(.11+.17*j));
  while(1){size_t ni=min((size_t)7,23-pos),no=cap;
    for(j=0;j<ch;++j)a[j].n=0;
    if(pos<23){rc=lsx_dsd_f64_encode_process(&e,in+pos*ch,&ni,out,&no);CHECK(rc==SOX_DSD_NEED_INPUT||rc==SOX_DSD_NEED_OUTPUT);pos+=ni;}
    else {rc=lsx_dsd_f64_encode_finish(&e,out,&no);CHECK(rc==SOX_DSD_NEED_OUTPUT||rc==SOX_DSD_DONE);}
    for(j=0;j<ch;++j){CHECK(!a[j].failed && a[j].n==no);for(i=0;i<no;++i)CHECK(out[i*ch+j]==a[j].expected[i]);}
    produced+=no;CHECK(++loops<100000);if(rc==SOX_DSD_DONE)break;
  }
  CHECK(produced==(size_t)((23ULL*LSX_SDM1024_HZ+rate/2)/rate));
  for(j=0;j<ch;++j){lsx_sdm1024_state s;lsx_pcmdsd_report rep;
    CHECK(lsx_pcmdsd_sdm1024_state_get(e.channel[j],&s)==SOX_DSD_OK && eq(&s,&a[j].r));
    CHECK(lsx_pcmdsd_report_get(e.channel[j],&rep)==SOX_DSD_OK && rep.committed_frames==produced && rep.monitor.frames==produced && !rep.failure && rep.clip_ceiling_applied==0. && rep.applied_headroom_db==0.);
  }
  lsx_dsd_f64_encode_destroy(&e);return 0;
}
int main(int argc,char **argv)
{
  lsx_sdm1024 p[2];State r[2];uint64_t cpu=0,wall=0,frames=0;double x[2*N];
  const char *force=getenv("SOX_DSD_SDM1024_BACKEND");
  if(force && strcmp(force,"auto") && strcmp(force,"portable") &&
      strcmp(force,"avx") && strcmp(force,"avx2") && strcmp(force,"vl") &&
      strcmp(force,"fma") && strcmp(force,"zmm") && strcmp(force,"neon")) {
    fprintf(stderr,"unknown SDM1024 backend: %s\n",force);return 2;
  }
  if(lsx_sdm1024_init(p)) {
    fprintf(stderr,"SDM1024 backend unavailable: %s\n",force?force:"auto");return 77;
  }
  if(argc==2&&!strcmp(argv[1],"--self-test")){
    CHECK(!boundary());for(unsigned ch=1;ch<=3;++ch){CHECK(!frontend(ch,44100,512));CHECK(!frontend(ch,48000,127));}
    printf("{\"status\":\"pass\",\"mono\":\"%s\",\"pair\":\"%s\"}\n",p[0].backend,p[0].pair_backend);return 0;
  }
  unsigned ch;
  if(argc==3&&!strcmp(argv[1],"--stream")){
    ch=(unsigned)atoi(argv[2]);if(ch!=1&&ch!=2)return 2;
    for(unsigned j=0;j<ch;++j){CHECK(!lsx_sdm1024_init(&p[j]));CHECK(config_ok(p[j].config));r[j]=initial();}
    for(;;){size_t n=fread(x,sizeof *x,N*ch,stdin);if(n){CHECK(n%ch==0);n/=ch;CHECK(!compare(p,r,x,n,ch,1,&cpu,&wall));frames+=n;}if(feof(stdin))break;CHECK(!ferror(stdin));}
  } else if((argc==4||argc==5)&&!strcmp(argv[1],"--history")) {
    char *end;uint64_t requested=strtoull(argv[2],&end,10);double *table[2]={0};size_t len[2]={0};
    CHECK(*argv[2] && !*end && requested && argv[2][0]!='-');ch=(unsigned)(argc-3);
    for(unsigned j=0;j<ch;++j){FILE *f=fopen(argv[j+3],"rb");long bytes;
      CHECK(f && !fseek(f,0,SEEK_END));bytes=ftell(f);CHECK(bytes>0 && bytes%sizeof(double)==0 && bytes<=256L*1024*1024 && !fseek(f,0,SEEK_SET));
      len[j]=(size_t)bytes/sizeof(double);table[j]=malloc((size_t)bytes);CHECK(table[j] && fread(table[j],sizeof(double),len[j],f)==len[j] && !fclose(f));
      CHECK(!lsx_sdm1024_init(&p[j]));CHECK(config_ok(p[j].config));r[j]=initial();
    }
    while(frames<requested){size_t n=(size_t)min((uint64_t)N,requested-frames);
      for(size_t i=0;i<n;++i)for(unsigned j=0;j<ch;++j)x[i*ch+j]=table[j][(frames+i)%len[j]];
      CHECK(!compare(p,r,x,n,ch,1,&cpu,&wall));frames+=n;
    }
    for(unsigned j=0;j<ch;++j)free(table[j]);
  } else return 2;
  CHECK(frames);
  printf("{\"backend\":\"%s\",\"channels\":%u,\"frames\":%" PRIu64 ",\"cpu_ns\":%" PRIu64 ",\"wall_ns\":%" PRIu64 ",\"terminal_state_hex\":[",ch==1?p[0].backend:p[0].pair_backend,ch,frames,cpu,wall);
  for(unsigned j=0;j<ch;++j){const unsigned char *raw=(const unsigned char*)&p[j].state;printf("%s\"",j?",":"");for(size_t i=0;i<offsetof(lsx_sdm1024_state,coord)+sizeof p[j].state.coord;++i)printf("%02x",raw[i]);printf("\"");}
  puts("]}");return 0;
}
