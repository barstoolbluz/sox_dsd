/* OI-W2-02: the two PCM inputs must be the exact outputs of the restored
 * original short DSD64 fixture, independently decoded by R15 and head. */
#include "rate_internal.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static size_t read_words(const char *path,double *v,size_t cap)
{
  FILE *f=fopen(path,"rb");size_t n;
  assert(f);n=fread(v,sizeof(*v),cap,f);assert(n && feof(f) && !ferror(f));assert(!fclose(f));return n;
}
int main(int argc,char **argv)
{
  enum {N=10000,CAP=N*4};
  double *ref=calloc(N,sizeof(*ref)),*edge=calloc(N,sizeof(*edge)),*plain=calloc(CAP,sizeof(*plain));
  lsx_rate_pair *in=calloc(N,sizeof(*in)),*out=calloc(CAP,sizeof(*out));
  lsx_rate_f64_t *r=NULL,*p=NULL;
  lsx_rate_f64_checkpoint *checkpoint=NULL;
  lsx_rate_f64_config cfg={88200,352800,180.,95.,50};
  size_t n,m,used=0,made=0,pr=0,po=0,dirty=0;
  assert(argc==3 && ref && edge && plain && in && out);
  n=read_words(argv[1],ref,N);m=read_words(argv[2],edge,N);assert(n==m);
  for(size_t i=0;i<n;++i){in[i].reference=ref[i];in[i].continued=edge[i];if(memcmp(ref+i,edge+i,sizeof(double)))++dirty;}
  assert(dirty);
  assert(lsx_rate_f64_create_paced(&cfg,&r)==SOX_DSD_OK);
  assert(lsx_rate_f64_create_pair(&cfg,1,&p)==SOX_DSD_OK);
  while(used<n) {
    size_t take=n-used, capacity=CAP-made;
    sox_dsd_status_t st=lsx_rate_f64_process(r,ref+used,&take,plain+made,&capacity);
    assert(st==SOX_DSD_NEED_INPUT || st==SOX_DSD_NEED_OUTPUT);assert(take||capacity);used+=take;made+=capacity;
  }
  while(made<n*4){size_t cap=CAP-made;sox_dsd_status_t st=lsx_rate_f64_finish(r,n*4,plain+made,&cap);assert(st==SOX_DSD_DONE || st==SOX_DSD_NEED_OUTPUT);assert(cap);made+=cap;}
  /* Save before consumption, exercise a mixed-size partial call and restore. */
  assert(lsx_rate_f64_save(p,&checkpoint));
  {size_t a=n,b=17;assert(lsx_rate_f64_process_pair(p,in,&a,out,&b)>=0);assert(a||b);}
  assert(lsx_rate_f64_restore_ready(p,checkpoint));lsx_rate_f64_restore(p,checkpoint);
  while(pr<n){size_t a=n-pr,b=CAP-po;sox_dsd_status_t st=lsx_rate_f64_process_pair(p,in+pr,&a,out+po,&b);assert(st==SOX_DSD_NEED_INPUT||st==SOX_DSD_NEED_OUTPUT);assert(a||b);pr+=a;po+=b;}
  while(po<n*4){size_t b=CAP-po;sox_dsd_status_t st=lsx_rate_f64_finish_pair(p,n*4,out+po,&b);assert(st==SOX_DSD_DONE||st==SOX_DSD_NEED_OUTPUT);assert(b);po+=b;}
  assert(po==made);
  dirty=0;
  for(size_t i=0;i<po;++i){
    assert(!memcmp(&out[i].reference,plain+i,sizeof(double)));
    /* Whole-support conservative bound from original source extent (43) and
     * actual 1945 taps at 4x.  No changed word may escape it. */
    if(memcmp(&out[i].reference,&out[i].continued,sizeof(double))){
      assert(i<43*4+1945 || i>=po-(43*4+1945));++dirty;
    }
  }
  assert(dirty);printf("PASS paired reference words %zu, corrected words %zu\n",po,dirty);
  lsx_rate_f64_checkpoint_destroy(checkpoint);lsx_rate_f64_destroy(r);lsx_rate_f64_destroy(p);
  free(ref);free(edge);free(plain);free(in);free(out);return 0;
}
