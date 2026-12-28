/* OI-W2-02: the inputs must be the exact outputs of the restored original
 * short DSD64 fixture, independently decoded by R15 and head. */
#include "rate_internal.h"
#include "pcmdsd.h"
#include "dsd_decode.h"
#include "dsd_f64.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static size_t read_words(const char *path,double *v,size_t cap)
{
  FILE *f=fopen(path,"rb");size_t n;
  assert(f);n=fread(v,sizeof(*v),cap,f);assert(n && feof(f) && !ferror(f));assert(!fclose(f));return n;
}
static void process_plain(lsx_rate_f64_t *r,const double *in,size_t n,double *out,size_t cap)
{
  size_t used=0,made=0;
  while(used<n){
    size_t a=n-used,b=cap-made;
    sox_dsd_status_t st=lsx_rate_f64_process(r,in+used,&a,out+made,&b);
    assert(st==SOX_DSD_NEED_INPUT || st==SOX_DSD_NEED_OUTPUT);assert(a||b);used+=a;made+=b;
  }
  while(made<cap){
    size_t b=cap-made;sox_dsd_status_t st=lsx_rate_f64_finish(r,cap,out+made,&b);
    assert(st==SOX_DSD_DONE || st==SOX_DSD_NEED_OUTPUT);assert(b);made+=b;
  }
}
static void process_pair(lsx_rate_f64_t *p,const lsx_rate_pair *in,size_t n,lsx_rate_pair *out,size_t cap)
{
  size_t used=0,made=0;lsx_rate_f64_checkpoint *checkpoint=NULL;
  /* Capture nonempty FIFO state, then consume and roll back. */
  {
    size_t a=17,b=19;sox_dsd_status_t st=lsx_rate_f64_process_pair(p,in,&a,out,&b);
    assert(st==SOX_DSD_NEED_INPUT||st==SOX_DSD_NEED_OUTPUT);assert(a);used=a;made=b;
  }
  assert(lsx_rate_f64_save(p,&checkpoint));
  {
    size_t a=n-used,b=17;sox_dsd_status_t st=lsx_rate_f64_process_pair(p,in+used,&a,out+made,&b);
    assert(st==SOX_DSD_NEED_INPUT||st==SOX_DSD_NEED_OUTPUT);assert(a||b);
  }
  assert(lsx_rate_f64_restore_ready(p,checkpoint));lsx_rate_f64_restore(p,checkpoint);
  while(used<n){
    size_t a=n-used,b=cap-made;sox_dsd_status_t st=lsx_rate_f64_process_pair(p,in+used,&a,out+made,&b);
    assert(st==SOX_DSD_NEED_INPUT||st==SOX_DSD_NEED_OUTPUT);assert(a||b);used+=a;made+=b;
  }
  while(made<cap){
    size_t b=cap-made;sox_dsd_status_t st=lsx_rate_f64_finish_pair(p,cap,out+made,&b);
    assert(st==SOX_DSD_DONE||st==SOX_DSD_NEED_OUTPUT);assert(b);made+=b;
  }
  lsx_rate_f64_checkpoint_destroy(checkpoint);
}
static lsx_rate_pair *run(const lsx_rate_pair *in,size_t n,unsigned f,unsigned t,size_t reach,unsigned exact)
{
  size_t cap=(size_t)((uint64_t)n*t/f),dirty=0;
  double *src=calloc(n,sizeof(*src)),*plain=calloc(cap,sizeof(*plain)),*continued=calloc(cap,sizeof(*continued));
  lsx_rate_pair *out=calloc(cap,sizeof(*out)),*sibling=calloc(cap,sizeof(*sibling));
  lsx_rate_f64_t *r=NULL,*c=NULL,*p=NULL,*q=NULL;
  lsx_rate_f64_config cfg={f,t,180.,95.,50};
  double max_error=0.;
  assert(src&&plain&&continued&&out&&sibling);
  assert((exact?lsx_rate_f64_create_paced(&cfg,&r):lsx_rate_f64_create_legacy_effect(&cfg,&r))==SOX_DSD_OK);
  assert((exact?lsx_rate_f64_create_paced(&cfg,&c):lsx_rate_f64_create_legacy_effect(&cfg,&c))==SOX_DSD_OK);
  assert(lsx_rate_f64_create_pair(&cfg,exact,&p)==SOX_DSD_OK);
  assert(lsx_rate_f64_clone_pristine(p,&q)==SOX_DSD_OK);
  for(size_t i=0;i<n;++i)src[i]=in[i].reference;
  process_plain(r,src,n,plain,cap);
  for(size_t i=0;i<n;++i)src[i]=in[i].continued;
  process_plain(c,src,n,continued,cap);
  process_pair(p,in,n,out,cap);
  lsx_rate_f64_destroy(p); /* shared coefficients must outlive the donor */
  process_pair(q,in,n,sibling,cap);
  assert(!memcmp(out,sibling,cap*sizeof(*out)));
  for(size_t i=0;i<cap;++i){
    double err=fabs(out[i].continued-continued[i]);
    if(err>max_error)max_error=err;
    assert(!memcmp(&out[i].reference,plain+i,sizeof(double)));
    if(memcmp(&out[i].reference,&out[i].continued,sizeof(double))){
      assert(i<reach || i>=cap-reach);++dirty;
    }
  }
  assert(dirty && max_error<1e-12);
  printf("PASS %u -> %u exact=%u reference words %zu, corrected words %zu, maximum continued error %.17g\n",f,t,exact,cap,dirty,max_error);
  lsx_rate_f64_destroy(r);lsx_rate_f64_destroy(c);lsx_rate_f64_destroy(q);
  free(src);free(plain);free(continued);free(sibling);return out;
}
typedef struct {double *v;size_t n,cap;} capture;
static void admitted(void *opaque,const double *v,size_t n)
{
  capture *c=opaque;assert(n<=c->cap-c->n);
  memcpy(c->v+c->n,v,n*sizeof(*v));c->n+=n;
}
static void core(const lsx_rate_pair *in,size_t n,unsigned exact,unsigned peak)
{
  const lsx_pcmdsd_profile *profile=lsx_pcmdsd_profile_find_id(11289600,"encode.mastering.v4.dsd256");
  lsx_pcmdsd *r=NULL,*p=NULL;
  lsx_pcmdsd_report a,b;
  size_t cap=n*128;
  capture x={calloc(cap,sizeof(double)),0,cap},y={calloc(cap,sizeof(double)),0,cap};
  double *ref=calloc(n,sizeof(*ref));
  sox_sample_t output[512];
  assert(profile&&x.v&&y.v&&ref);
  for(size_t i=0;i<n;++i)ref[i]=in[i].reference;
  assert(lsx_pcmdsd_create_profile_pair(88200,profile,1.,0,0,0,exact,NULL,&p)==SOX_DSD_OK);
  assert((exact?lsx_pcmdsd_create_profile_paced(88200,profile,1.,0,0,0,&r):
      lsx_pcmdsd_create_profile_pair(88200,profile,1.,0,0,0,exact,NULL,&r))==SOX_DSD_OK);
  lsx_rate_pair *same=calloc(n,sizeof(*same));assert(same);
  for(size_t i=0;i<n;++i)same[i].reference=same[i].continued=ref[i];
  lsx_pcmdsd_set_clip(p,1);lsx_pcmdsd_set_clip(r,1);
  lsx_pcmdsd_set_gain(p,.9);lsx_pcmdsd_set_gain(r,.9);
  if(peak){lsx_pcmdsd_set_peak_scan(p);lsx_pcmdsd_set_peak_scan(r);}
  lsx_pcmdsd_observe_admitted(r,admitted,&x);lsx_pcmdsd_observe_admitted(p,admitted,&y);
  for(unsigned j=0;j<2;++j){
    lsx_pcmdsd *c=j?p:r;const lsx_rate_pair *v=j?in:same;size_t used=0;
    while(used<n){
      size_t take=n-used,got=512;sox_dsd_status_t st=(!j&&exact)?lsx_pcmdsd_process(c,ref+used,&take,output,&got):
          lsx_pcmdsd_process_pair(c,v+used,&take,output,&got);
      assert(st==SOX_DSD_NEED_INPUT||st==SOX_DSD_NEED_OUTPUT);assert(take||got);used+=take;
    }
    for(;;){
      size_t got=512;sox_dsd_status_t st=lsx_pcmdsd_finish(c,output,&got);
      assert(st==SOX_DSD_DONE||st==SOX_DSD_NEED_OUTPUT);
      if(st==SOX_DSD_DONE)break;
      assert(got);
    }
  }
  assert(x.n==cap&&y.n==cap);
  assert(lsx_pcmdsd_report_get(r,&a)==SOX_DSD_OK&&lsx_pcmdsd_report_get(p,&b)==SOX_DSD_OK);
  size_t dirty=0;
  for(size_t i=0;i<cap;++i)if(memcmp(x.v+i,y.v+i,sizeof(double))){
    assert(!peak && (i<87833||i>=cap-87833));++dirty;
  }
  assert(peak?!dirty:dirty!=0);
  if(peak)assert(!memcmp(&a.peak,&b.peak,sizeof(double)));
  printf("PASS composite exact=%u peak=%u native words %zu differences %zu\n",exact,peak,cap,dirty);
  lsx_pcmdsd_destroy(r);lsx_pcmdsd_destroy(p);free(x.v);free(y.v);free(ref);free(same);
}
static void decoder_reference(const char *fixture,const char *raw)
{
  sox_format_t *file;
  sox_dsd_decode_options_t options;
  sox_dsd_decoder_t *r=NULL,*c=NULL;
  sox_sample_t native[1024];
  double reference[512],continued[512],expected[512];
  size_t total=0,dirty=0;
  FILE *f=fopen(raw,"rb");assert(f);
  assert(sox_init()==SOX_SUCCESS);
  file=sox_open_read(fixture,NULL,NULL,NULL);assert(file && file->signal.channels==2 && file->signal.rate==2822400);
  sox_dsd_decode_options_init(&options);options.native_hz=2822400;options.output_hz=88200;options.channels=2;
  assert(sox_dsd_decoder_create(&options,&r)==SOX_DSD_OK);
  assert(sox_dsd_decoder_create(&options,&c)==SOX_DSD_OK);
  assert(lsx_dsd_decoder_reference_boundary(r)==SOX_DSD_OK);
  for(;;){
    size_t n=sox_read(file,native,1024),used=0;assert(!(n%2));
    if(!n)break;
    while(used<n/2){
      size_t a=n/2-used,b=a,x=256,y=x;
      sox_dsd_status_t rs=sox_dsd_decoder_process(r,native+used*2,&a,reference,&x);
      sox_dsd_status_t cs=sox_dsd_decoder_process(c,native+used*2,&b,continued,&y);
      assert(rs==cs && (rs==SOX_DSD_NEED_INPUT||rs==SOX_DSD_NEED_OUTPUT) && a==b&&x==y&&(a||x));
      assert(fread(expected,sizeof(double),x*2,f)==x*2);
      assert(!memcmp(expected,reference,x*2*sizeof(double)));
      for(size_t i=0;i<x*2;++i)if(memcmp(reference+i,continued+i,sizeof(double)))++dirty;
      total+=x;used+=a;
    }
  }
  for(;;){
    size_t x=256,y=x;sox_dsd_status_t rs=sox_dsd_decoder_finish(r,reference,&x),cs=sox_dsd_decoder_finish(c,continued,&y);
    assert(rs==cs && (rs==SOX_DSD_NEED_OUTPUT||rs==SOX_DSD_DONE) && x==y);
    assert(fread(expected,sizeof(double),x*2,f)==x*2);
    assert(!memcmp(expected,reference,x*2*sizeof(double)));
    for(size_t i=0;i<x*2;++i)if(memcmp(reference+i,continued+i,sizeof(double)))++dirty;
    total+=x;if(rs==SOX_DSD_DONE)break;assert(x);
  }
  assert(total==8820&&dirty&&fgetc(f)==EOF&&!ferror(f));assert(!fclose(f));
  printf("PASS reference decoder %zu stereo frames, %zu changed channel words\n",total,dirty);
  sox_dsd_decoder_destroy(r);sox_dsd_decoder_destroy(c);assert(sox_close(file)==SOX_SUCCESS);sox_quit();
}
/* Generalized pairing: every SRC stage type, every encoder profile, both
 * clocks. The literal reach below comes from the -V4 stage logs (filter
 * length and L/M of each stage, half-band pre+post), never from the
 * implementation's own dirty mapping. Only the first and last E source
 * words carry a continued value different from the reference. */
enum {E=64};
typedef struct {unsigned half,taps,L,M;} stage_spec;
typedef struct {unsigned from,to,count;stage_spec s[4];} chain_spec;
static const chain_spec chains[]={
  {176400,88200,1,{{0,973,1,2}}},
  {352800,88200,2,{{1,48,1,2},{0,1005,1,2}}},
  {705600,88200,3,{{1,48,1,2},{1,48,1,2},{0,1025,1,2}}},
  {88200,176400,1,{{0,973,2,1}}},
  {352800,176400,1,{{0,973,1,2}}},
  {705600,176400,2,{{1,48,1,2},{0,1005,1,2}}},
  {88200,352800,1,{{0,1945,4,1}}},
  {176400,352800,1,{{0,973,2,1}}},
  {705600,352800,1,{{0,973,1,2}}},
  {88200,705600,2,{{0,1005,2,1},{0,201,4,1}}},
  {176400,705600,1,{{0,1945,4,1}}},
  {352800,705600,1,{{0,973,2,1}}},
  {88200,2822400,2,{{0,2009,4,1},{0,273,8,1}}},
  {176400,5644800,2,{{0,2009,4,1},{0,273,8,1}}},
  {352800,11289600,2,{{0,2009,4,1},{0,273,8,1}}},
  {352800,22579200,2,{{0,2009,4,1},{0,545,16,1}}},
  {705600,45158400,2,{{0,2009,4,1},{0,545,16,1}}},
};
static const chain_spec *chain(unsigned from,unsigned to)
{
  for (size_t i=0;i<sizeof(chains)/sizeof(*chains);++i)
    if (chains[i].from==from && chains[i].to==to) return &chains[i];
  return NULL;
}
/* Whole-stage support of one chain, in samples at rate `at`. */
static double chain_support(const chain_spec *c,double at)
{
  double rate=c->from,sup=0.;
  for (unsigned i=0;i<c->count;++i) {
    const stage_spec *s=&c->s[i];
    sup+=(s->half?(double)s->taps:(double)s->taps/s->L)*at/rate;
    rate=rate*s->L/s->M;
  }
  assert(rate==c->to);
  return sup;
}
static void synthetic(lsx_rate_pair *v,size_t n,double hz,unsigned seed)
{
  uint64_t x=0x9e3779b97f4a7c15u*(seed+1);
  for (size_t i=0;i<n;++i) {
    double t=(double)i/hz;
    x^=x<<13;x^=x>>7;x^=x<<17;
    v[i].reference=.21*sin(2*M_PI*997.*t+seed)+.09*sin(2*M_PI*6133.*t)+
        1e-3*((double)(x>>11)/9007199254740992.-.5);
    v[i].continued=v[i].reference;
    if (i<E || i>=n-E) v[i].continued=v[i].reference*(1.+1e-3*((i%7)+1))+1e-6;
  }
}
static void src_case(const chain_spec *c,unsigned exact)
{
  /* An integral output count; long enough for an interior. */
  size_t n=(size_t)c->from/20u;
  lsx_rate_pair *in=calloc(n,sizeof(*in));
  double sup=chain_support(c,c->from);
  size_t reach=(size_t)ceil((E+sup)*c->to/c->from);
  assert(in);
  synthetic(in,n,c->from,c->from/1000u+exact);
  lsx_rate_pair *out=run(in,n,c->from,c->to,reach,exact);
  size_t cap=(size_t)((uint64_t)n*c->to/c->from);
  assert(cap>2*reach);
  /* All-clean input: the continued word is the reference word, everywhere. */
  for (size_t i=0;i<n;++i) in[i].continued=in[i].reference;
  {
    lsx_rate_f64_t *p=NULL;lsx_rate_f64_config cfg={c->from,c->to,180.,95.,50};
    lsx_rate_pair *same=calloc(cap,sizeof(*same));
    assert(same && lsx_rate_f64_create_pair(&cfg,exact,&p)==SOX_DSD_OK);
    process_pair(p,in,n,same,cap);
    for (size_t i=0;i<cap;++i) {
      assert(!memcmp(&same[i].reference,&same[i].continued,sizeof(double)));
      assert(!memcmp(&same[i].reference,&out[i].reference,sizeof(double)));
    }
    lsx_rate_f64_destroy(p);free(same);
  }
  free(in);free(out);
}
static void native_bound(unsigned source,const lsx_pcmdsd_profile *q,size_t *bound)
{
  const chain_spec *a=source==q->working_hz?NULL:chain(source,q->working_hz);
  const chain_spec *b=chain(q->working_hz,q->native_hz);
  assert(b && (a || source==q->working_hz));
  /* Same composition as the route bound: decoder edge, every SRC stage,
   * then the prefilter at the working rate. */
  double sup=(a?chain_support(a,source):0.)+chain_support(b,q->working_hz)*source/q->working_hz;
  *bound=(size_t)ceil((E+sup)*q->native_hz/source)+(size_t)q->taps*(q->native_hz/q->working_hz);
}
static const char *const encoders[]={
  "encode.mastering.v3.dsd64","encode.mastering.v3.dsd128","encode.mastering.v4.dsd256",
  "encode.mastering.v1.dsd256","encode.mastering.v3.dsd512","encode.mastering.v2.dsd512",
  "encode.mastering.v2.dsd1024","encode.sdm7.v1.dsd64","encode.sdm10.v1.dsd64",
  "encode.sdm12.v1.dsd64","encode.sdm1024.v1.dsd1024"};
static const unsigned sources[]={88200,176400,352800,705600};
static const lsx_pcmdsd_profile *encoder_profile(const char *id)
{
  static const unsigned rates[]={2822400,5644800,11289600,22579200,45158400};
  for (size_t i=0;i<5;++i) {
    const lsx_pcmdsd_profile *q=lsx_pcmdsd_profile_find_id(rates[i],id);
    if (q) return q;
  }
  return NULL;
}
static void composite(const char *id,unsigned source,unsigned exact)
{
  const lsx_pcmdsd_profile *q=encoder_profile(id);
  size_t n=source/25u,bound,dirty=0;
  lsx_pcmdsd *r=NULL,*p=NULL,*s=NULL;
  lsx_rate_pair *in=calloc(n,sizeof(*in)),*same=calloc(n,sizeof(*same));
  double *ref=calloc(n,sizeof(*ref));
  size_t cap=(size_t)((uint64_t)n*q->native_hz/source)+1;
  capture x={calloc(cap,sizeof(double)),0,cap},y={calloc(cap,sizeof(double)),0,cap},
      z={calloc(cap,sizeof(double)),0,cap};
  sox_sample_t output[512];
  assert(q && in && same && ref && x.v && y.v && z.v);
  native_bound(source,q,&bound);
  synthetic(in,n,source,source/1000u);
  for (size_t i=0;i<n;++i) {ref[i]=in[i].reference;same[i].reference=same[i].continued=ref[i];}
  assert(lsx_pcmdsd_create_profile_pair(source,q,1.,0,0,0,exact,NULL,&p)==SOX_DSD_OK);
  assert(lsx_pcmdsd_create_profile_pair(source,q,1.,0,0,0,exact,NULL,&s)==SOX_DSD_OK);
  if (exact) assert(lsx_pcmdsd_create_profile_paced(source,q,1.,0,0,0,&r)==SOX_DSD_OK);
  lsx_pcmdsd *all[3]={r,p,s};capture *seen[3]={&x,&y,&z};
  for (unsigned j=0;j<3;++j) if (all[j]) {
    lsx_pcmdsd_set_clip(all[j],1);lsx_pcmdsd_set_gain(all[j],.9);
    lsx_pcmdsd_observe_admitted(all[j],admitted,seen[j]);
  }
  for (unsigned j=0;j<3;++j) {
    lsx_pcmdsd *c=all[j];const lsx_rate_pair *v=j==1?in:same;size_t used=0;
    if (!c) continue;
    while (used<n) {
      size_t take=n-used,got=512;
      sox_dsd_status_t st=!j?lsx_pcmdsd_process(c,ref+used,&take,output,&got):
          lsx_pcmdsd_process_pair(c,v+used,&take,output,&got);
      assert(st==SOX_DSD_NEED_INPUT||st==SOX_DSD_NEED_OUTPUT);assert(take||got);used+=take;
    }
    for (;;) {
      size_t got=512;sox_dsd_status_t st=lsx_pcmdsd_finish(c,output,&got);
      assert(st==SOX_DSD_DONE||st==SOX_DSD_NEED_OUTPUT);
      if (st==SOX_DSD_DONE) break;
      assert(got);
    }
  }
  /* The all-clean pair is the plain reference computation, bit for bit. */
  assert(y.n==z.n && (!r || x.n==z.n) && z.n>2*bound);
  if (r) assert(!memcmp(x.v,z.v,z.n*sizeof(double)));
  for (size_t i=0;i<z.n;++i) if (memcmp(y.v+i,z.v+i,sizeof(double))) {
    if (!(i<bound || i>=z.n-bound)) {
      fprintf(stderr,"FAIL %s from %u exact=%u: interior word %zu of %zu differs (bound %zu)\n",
          id,source,exact,i,z.n,bound);
      abort();
    }
    ++dirty;
  }
  assert(dirty);
  printf("PASS composite %s from %u exact=%u native words %zu edge differences %zu bound %zu\n",
      id,source,exact,z.n,dirty,bound);
  lsx_pcmdsd_destroy(r);lsx_pcmdsd_destroy(p);lsx_pcmdsd_destroy(s);
  free(x.v);free(y.v);free(z.v);free(in);free(same);free(ref);
}
/* Speculative channel snapshots must restore the paired reference too. */
static void checkpoints(const char *id,unsigned predictive)
{
  const lsx_pcmdsd_profile *q=encoder_profile(id);
  const unsigned source=176400;
  size_t n=source/25u,made[2]={0,0};
  lsx_rate_pair *in=calloc(n,sizeof(*in));
  size_t cap=(size_t)((uint64_t)n*q->native_hz/source)+1024;
  sox_sample_t *bits[2]={calloc(cap,sizeof(sox_sample_t)),calloc(cap,sizeof(sox_sample_t))};
  assert(q && in && bits[0] && bits[1]);
  synthetic(in,n,source,7);
  for (unsigned j=0;j<2;++j) {
    lsx_pcmdsd *p=NULL;size_t used=0;unsigned step=0;
    assert(lsx_pcmdsd_create_profile_pair(source,q,1.,0,0,0,1,NULL,&p)==SOX_DSD_OK);
    lsx_pcmdsd_set_clip(p,1);lsx_pcmdsd_set_gain(p,.9);
    while (used<n) {
      size_t take=n-used<300?n-used:300,got=512;
      if (j && step%3==1) {
        /* Advance a long speculative run through every paired buffer, then
         * roll back to the snapshot. */
        lsx_pcmdsd_fast_checkpoint *f=NULL;lsx_pcmdsd_predictive_checkpoint *g=NULL;
        sox_sample_t scratch[512];size_t ahead=used;
        assert(predictive?lsx_pcmdsd_predictive_save(p,&g,SIZE_MAX):lsx_pcmdsd_fast_save(p,&f,NULL,SIZE_MAX));
        for (unsigned k=0;k<64 && ahead<n;++k) {
          size_t a=n-ahead,b=512;
          sox_dsd_status_t ss=lsx_pcmdsd_process_pair(p,in+ahead,&a,scratch,&b);
          assert(ss==SOX_DSD_NEED_INPUT||ss==SOX_DSD_NEED_OUTPUT);ahead+=a;
        }
        assert(predictive?lsx_pcmdsd_predictive_restore(p,g):lsx_pcmdsd_fast_restore(p,f));
        lsx_pcmdsd_predictive_checkpoint_destroy(g);lsx_pcmdsd_fast_checkpoint_destroy(f);
      }
      sox_dsd_status_t st=lsx_pcmdsd_process_pair(p,in+used,&take,bits[j]+made[j],&got);
      assert(st==SOX_DSD_NEED_INPUT||st==SOX_DSD_NEED_OUTPUT);assert(take||got);
      used+=take;made[j]+=got;++step;assert(made[j]+512<=cap);
    }
    for (;;) {
      size_t got=512;sox_dsd_status_t st=lsx_pcmdsd_finish(p,bits[j]+made[j],&got);
      assert(st==SOX_DSD_DONE||st==SOX_DSD_NEED_OUTPUT);made[j]+=got;
      if (st==SOX_DSD_DONE) break;
      assert(got && made[j]+512<=cap);
    }
    lsx_pcmdsd_destroy(p);
  }
  assert(made[0]==made[1] && !memcmp(bits[0],bits[1],made[0]*sizeof(sox_sample_t)));
  printf("PASS %s checkpoint %s restore of paired state, %zu bits\n",id,predictive?"predictive":"fast",made[0]);
  free(in);free(bits[0]);free(bits[1]);
}
/* Binary64 stereo encoder: paired input keeps the profile's own channel
 * scheduler (the DSD1024 stereo pair pump included) and packed output. */
static void stereo_encoder(const char *id,unsigned source,unsigned packed)
{
  const lsx_pcmdsd_profile *q=encoder_profile(id);
  size_t n=source/25u,bound,used=0,dirty=0;
  lsx_dsd_f64_encoder plain,pair;
  lsx_rate_pair *v[2]={calloc(n,sizeof(lsx_rate_pair)),calloc(n,sizeof(lsx_rate_pair))};
  double *a=calloc(2*n,sizeof(double)),*b=calloc(4*n,sizeof(double));
  size_t cap=(size_t)((uint64_t)n*q->native_hz/source)+1;
  capture x[2],y[2];
  assert(q && v[0] && v[1] && a && b);
  native_bound(source,q,&bound);
  for (unsigned c=0;c<2;++c) {
    synthetic(v[c],n,source,11+c);
    x[c]=(capture){calloc(cap,sizeof(double)),0,cap};y[c]=(capture){calloc(cap,sizeof(double)),0,cap};
  }
  for (size_t i=0;i<n;++i) for (unsigned c=0;c<2;++c) {
    a[2*i+c]=v[c][i].reference;
    b[4*i+2*c]=v[c][i].reference;b[4*i+2*c+1]=v[c][i].continued;
  }
  assert(lsx_dsd_f64_encode_init_selected(&plain,source,q->native_hz,2,1.,.9,true,id,0)==SOX_DSD_OK);
  assert(lsx_dsd_f64_encode_init_selected_pair(&pair,source,q->native_hz,2,1.,.9,true,id,0)==SOX_DSD_OK);
  for (unsigned c=0;c<2;++c) {
    lsx_pcmdsd_observe_admitted(plain.channel[c],admitted,&x[c]);
    lsx_pcmdsd_observe_admitted(pair.channel[c],admitted,&y[c]);
  }
  if (packed) assert(lsx_dsd_f64_encode_packed_supported(&plain) && lsx_dsd_f64_encode_packed_supported(&pair));
  for (unsigned j=0;j<2;++j) {
    lsx_dsd_f64_encoder *e=j?&pair:&plain;const double *w=j?b:a;
    sox_sample_t out[2*LSX_DSD_F64_ENCODE_OUTPUT];sox_dsd_packed_block_t blk;
    uint64_t generation=0;used=0;
    while (used<n) {
      size_t take=n-used<LSX_DSD_F64_ENCODE_INPUT?n-used:LSX_DSD_F64_ENCODE_INPUT,offset=0;
      while (offset<take) {
        size_t t=take-offset,m=LSX_DSD_F64_ENCODE_OUTPUT;
        sox_dsd_status_t st=packed?lsx_dsd_f64_encode_process_owned_packed(e,
            w+(used+offset)*(j?4:2),&t,generation,offset,&blk,&m):
            lsx_dsd_f64_encode_process(e,w+(used+offset)*(j?4:2),&t,out,&m);
        assert(st==SOX_DSD_NEED_INPUT||st==SOX_DSD_NEED_OUTPUT);assert(t||m);offset+=t;
      }
      used+=take;generation+=take;
    }
    for (;;) {
      size_t m=LSX_DSD_F64_ENCODE_OUTPUT;
      sox_dsd_status_t st=packed?lsx_dsd_f64_encode_finish_packed(e,&blk,&m):lsx_dsd_f64_encode_finish(e,out,&m);
      assert(st==SOX_DSD_DONE||st==SOX_DSD_NEED_OUTPUT);
      if (st==SOX_DSD_DONE) break;
    }
  }
  for (unsigned c=0;c<2;++c) {
    const char *k0=lsx_pcmdsd_kernel_name(plain.channel[c]),*k1=lsx_pcmdsd_kernel_name(pair.channel[c]);
    if (!k0 || !k1 || strcmp(k0,k1)) {
      fprintf(stderr,"FAIL %s stereo packed=%u: paired channel %u kernel %s, plain %s\n",id,packed,c,k1?k1:"-",k0?k0:"-");
      abort();
    }
    assert(x[c].n==y[c].n && x[c].n>2*bound);
    for (size_t i=0;i<x[c].n;++i) if (memcmp(x[c].v+i,y[c].v+i,sizeof(double))) {
      if (!(i<bound || i>=x[c].n-bound)) {
        fprintf(stderr,"FAIL %s stereo packed=%u channel %u: interior word %zu differs (bound %zu)\n",id,packed,c,i,bound);
        abort();
      }
      ++dirty;
    }
    free(x[c].v);free(y[c].v);free(v[c]);
  }
  assert(dirty);
  printf("PASS stereo binary64 %s from %u packed=%u edge differences %zu\n",id,source,packed,dirty);
  lsx_dsd_f64_encode_destroy(&plain);lsx_dsd_f64_encode_destroy(&pair);free(a);free(b);
}
/* Every implicit transcode, every decode source rate and encoder, pairs. */
static void route_admission(void)
{
  static const unsigned natives[]={2822400,5644800,11289600,22579200,45158400};
  size_t refused=0;
  for (size_t i=0;i<5;++i) {
    const lsx_dsd_frontend_profile *front=lsx_dsd_frontend_profile_find(natives[i],LSX_DSD_PROFILE_MASTERING);
    assert(front);
    for (size_t j=0;j<sizeof(encoders)/sizeof(*encoders);++j) {
      const lsx_pcmdsd_profile *q=encoder_profile(encoders[j]);
      if (!q || q->native_hz==natives[i]) continue;
      if (!lsx_dsd_f64_transcode_pair_supported(natives[i],SOX_DSD_DECODE_MASTERING,
            front->intermediate_hz,q->native_hz,q->id)) {
        fprintf(stderr,"FAIL unpaired transcode %u -> %s\n",natives[i],q->id);++refused;
      }
    }
  }
  assert(!refused);
  printf("PASS every implicit transcode route admits the paired reference\n");
}
static int selected(int argc,char **argv,const char *name)
{
  if (argc<3) return 1;
  for (int i=2;i<argc;++i) if (!strcmp(argv[i],name)) return 1;
  return 0;
}
static int synthetic_suite(int argc,char **argv)
{
  if (selected(argc,argv,"routes")) route_admission();
  if (selected(argc,argv,"src"))
    for (size_t i=0;i<sizeof(chains)/sizeof(*chains);++i)
      for (unsigned exact=0;exact<=1;++exact) src_case(&chains[i],exact);
  if (selected(argc,argv,"composite"))
    for (size_t j=0;j<sizeof(encoders)/sizeof(*encoders);++j)
      for (size_t i=0;i<sizeof(sources)/sizeof(*sources);++i)
        for (unsigned exact=0;exact<=1;++exact) composite(encoders[j],sources[i],exact);
  if (selected(argc,argv,"checkpoint")) {
    checkpoints("encode.mastering.v3.dsd64",0);checkpoints("encode.mastering.v3.dsd128",0);
    checkpoints("encode.sdm10.v1.dsd64",0);checkpoints("encode.mastering.v4.dsd256",0);
    checkpoints("encode.sdm7.v1.dsd64",1);checkpoints("encode.sdm12.v1.dsd64",1);
  }
  if (selected(argc,argv,"stereo")) {
    static const char *const f64[]={"encode.mastering.v3.dsd64","encode.mastering.v3.dsd128",
      "encode.mastering.v4.dsd256","encode.mastering.v3.dsd512","encode.sdm1024.v1.dsd1024",
      "encode.sdm7.v1.dsd64","encode.sdm10.v1.dsd64","encode.sdm12.v1.dsd64"};
    for (size_t j=0;j<sizeof(f64)/sizeof(*f64);++j)
      for (unsigned packed=0;packed<=1;++packed) {
        const lsx_pcmdsd_profile *q=encoder_profile(f64[j]);
        if (packed && (q->sdm512_r15)) continue; /* no packed R15 kernel */
        stereo_encoder(f64[j],352800,packed);
      }
  }
  return 0;
}
int main(int argc,char **argv)
{
  enum {N=10000};
  double *ref=calloc(N,sizeof(*ref)),*edge=calloc(N,sizeof(*edge));
  lsx_rate_pair *in=calloc(N,sizeof(*in));
  size_t n,m,dirty=0;
  if (argc==1 || (argc>=2 && !strcmp(argv[1],"synthetic"))) return synthetic_suite(argc,argv);
  assert(argc==5 && ref && edge && in);
  decoder_reference(argv[3],argv[4]);
  n=read_words(argv[1],ref,N);m=read_words(argv[2],edge,N);assert(n==m);
  for(size_t i=0;i<n;++i){in[i].reference=ref[i];in[i].continued=edge[i];if(memcmp(ref+i,edge+i,sizeof(double)))++dirty;}
  assert(dirty);
  /* Conservative original short source support (43 frames), and actual
   * -V4 filter lengths, not an empirical expansion of the owner bound. */
  for(unsigned exact=0;exact<=1;++exact){
    lsx_rate_pair *a=run(in,n,88200,352800,43*4+1945,exact);
    lsx_rate_pair *b=run(a,n*4,352800,11289600,(43*4+1945)*32+2009*8+273,exact);
    free(a);free(b);
    core(in,n,exact,0);core(in,n,exact,1);
  }
  free(ref);free(edge);free(in);return 0;
}
