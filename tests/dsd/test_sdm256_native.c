/* Exercise the actual composite native modulation boundary, not a second
 * copy of the recurrence. Output is big-endian packed native decisions. */
#include "sox_i.h"
#include "pcmdsd.h"
#include <fenv.h>
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do { if (!(x)) {fprintf(stderr,"line %d: %s\n",__LINE__,#x);return 1;} } while(0)
static lsx_pcmdsd *create(void)
{
  lsx_pcmdsd *p=NULL;
  if (lsx_pcmdsd_create(352800,11289600,.5,0,&p)!=SOX_DSD_OK) return NULL;
  return p;
}
static int state_equal(const lsx_r5_state *a,const lsx_r5_state *b)
{return a->samples==b->samples && a->history==b->history && !memcmp(a->q,b->q,sizeof a->q);}
static int self_test(void)
{
  lsx_pcmdsd *a=create(),*b=create();
  double x[1057];sox_sample_t y[1057],z[1057];lsx_r5_state sa,sb;lsx_pcmdsd_report r;
  size_t i;
  if(!a || !b){lsx_pcmdsd_destroy(a);lsx_pcmdsd_destroy(b);return 77;}
  for(i=0;i<1057;++i)x[i]=.25*sin((double)i/73.);
  CHECK(lsx_pcmdsd_modulate(a,x,y,1057)==SOX_DSD_OK);
  for(i=0;i<1057;++i)CHECK(lsx_pcmdsd_modulate(b,x+i,z+i,1)==SOX_DSD_OK);
  CHECK(!memcmp(y,z,sizeof y));
  CHECK(lsx_pcmdsd_r5_state_get(a,&sa)==SOX_DSD_OK && lsx_pcmdsd_r5_state_get(b,&sb)==SOX_DSD_OK && state_equal(&sa,&sb));
  CHECK(sa.samples==1057);
  /* An invalid native sample is rejected by R5 after committing exactly
   * the valid prefix. A differently partitioned valid prefix must agree. */
  x[3]=nextafter(.5,1.);
  CHECK(lsx_pcmdsd_modulate(a,x,y,4)!=SOX_DSD_OK);
  CHECK(lsx_pcmdsd_modulate(b,x,z,3)==SOX_DSD_OK);
  CHECK(lsx_pcmdsd_r5_state_get(a,&sa)==SOX_DSD_OK && lsx_pcmdsd_r5_state_get(b,&sb)==SOX_DSD_OK && state_equal(&sa,&sb));
  lsx_pcmdsd_report_get(a,&r);CHECK(r.first_bad_frame==1060 && r.failure==LSX_PCMDSD_INTERPOLATION_OVERLOAD && r.sdm256_status==1);
  x[0]=0.;CHECK(lsx_pcmdsd_modulate(a,x,y,1)!=SOX_DSD_OK);
  CHECK(!fesetround(FE_DOWNWARD));
  i=lsx_pcmdsd_modulate(b,x,y,1);CHECK(!fesetround(FE_TONEAREST));
  CHECK(i!=SOX_DSD_OK);lsx_pcmdsd_report_get(b,&r);CHECK(r.sdm256_status==4 && r.first_bad_frame==1060);
  CHECK(lsx_pcmdsd_modulate(b,x,y,1)!=SOX_DSD_OK);
  lsx_pcmdsd_destroy(a);lsx_pcmdsd_destroy(b);
  puts("PASS R5 native boundary: arbitrary length, partition, state, domain, FENV, latched failure");return 0;
}
int main(int argc,char **argv)
{
  lsx_pcmdsd *p;size_t n,blocks,k,i;double *x,dc=0;sox_sample_t *y;unsigned char *packed;
  const size_t pattern[]={1,7,63,513,4093,32769,257};int irregular,constant;
  if(argc==2&&!strcmp(argv[1],"--self-test"))return self_test();
  if(argc==2&&!strcmp(argv[1],"--avx2-capable")) {
#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
    return __builtin_cpu_supports("avx2") && __builtin_cpu_supports("popcnt") ? 0 : 77;
#else
    return 77;
#endif
  }
  if(argc!=5)return 2;
  n=(size_t)strtoull(argv[1],NULL,10);blocks=(size_t)strtoull(argv[2],NULL,10);
  if(!n || n>11289600 || !blocks || (strcmp(argv[3],"whole") && strcmp(argv[3],"irregular")))return 2;
  irregular=!strcmp(argv[3],"irregular");constant=strcmp(argv[4],"stdin")!=0;
  if(constant)dc=strtod(argv[4],NULL);
  p=create();CHECK(p);
  x=malloc(n*sizeof *x);y=malloc(n*sizeof *y);packed=malloc((n+7)/8);CHECK(x && y && packed);
  if(constant)for(i=0;i<n;++i)x[i]=dc;
  for(k=0;k<blocks;++k){
    size_t pos=0,j=0;lsx_r5_state s;
    if(!constant)CHECK(fread(x,sizeof *x,n,stdin)==n);
    while(pos<n){size_t m=irregular?pattern[j++%(sizeof pattern/sizeof *pattern)]:n;if(m>n-pos)m=n-pos;
      CHECK(lsx_pcmdsd_modulate(p,x+pos,y+pos,m)==SOX_DSD_OK);pos+=m;}
    memset(packed,0,(n+7)/8);
    for(i=0;i<n;++i)packed[i/8]|=(unsigned char)((y[i]>0)<<(7-i%8));
    CHECK(fwrite(packed,1,(n+7)/8,stdout)==(n+7)/8 && !fflush(stdout));
    CHECK(lsx_pcmdsd_r5_state_get(p,&s)==SOX_DSD_OK);
    fprintf(stderr,"STATE %" PRIu64 " %" PRIu32,s.samples,s.history);
    for(i=0;i<19;++i)fprintf(stderr," %a",s.q[i]);
    fputc('\n',stderr);fflush(stderr);
  }
  free(x);free(y);free(packed);lsx_pcmdsd_destroy(p);return 0;
}
