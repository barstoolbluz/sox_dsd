/* OI-W2-02: the inputs must be the exact outputs of the restored original
 * short DSD64 fixture, independently decoded by R15 and head. */
#include "rate_internal.h"
#include "pcmdsd.h"
#include "dsd_decode.h"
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
  size_t cap=n*(t/f),dirty=0;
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
int main(int argc,char **argv)
{
  enum {N=10000};
  double *ref=calloc(N,sizeof(*ref)),*edge=calloc(N,sizeof(*edge));
  lsx_rate_pair *in=calloc(N,sizeof(*in));
  size_t n,m,dirty=0;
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
