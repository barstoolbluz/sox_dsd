#include "sox_i.h"
#include "rate_internal.h"
#define C(x) do{if(!(x)){fprintf(stderr,"FAIL %d: %s\n",__LINE__,#x);return 1;}}while(0)
int main(void)
{
  size_t huge=SIZE_MAX/sizeof(double)+1;
  double x=.125,y=-1.;
  lsx_rate_f64_config cfg={44100,44100,180.,95.,50};
  lsx_rate_f64_t *p=NULL;size_t a=huge,b=huge;
  sox_dsd_status_t s;
  C(sox_init()==SOX_SUCCESS);
  C(lsx_rate_f64_create_paced(&cfg,&p)==SOX_DSD_OK);
  s=lsx_rate_f64_process(p,&x,&a,&y,&b);
  printf("identity status=%d consumed=%zu produced=%zu output=%g\n",s,a,b,y);
  C(s==SOX_DSD_BAD_ARGUMENT&&!a&&!b&&y==-1.);
  b=1;C(lsx_rate_f64_finish(p,1,&y,&b)==s&&!b);
  lsx_rate_f64_destroy(p);
  /* Nonidentity impossible input/output extent and finish extent are
   * rejected before any pointer arithmetic, padding or FIFO mutation. */
  cfg.output_hz=88200;
  for(unsigned i=0;i<3;i++){
    C(lsx_rate_f64_create_paced(&cfg,&p)==SOX_DSD_OK);
    a=i==0?huge:0;b=i==0?1:huge;
    s=i==2?lsx_rate_f64_finish(p,1,&y,&b):lsx_rate_f64_process(p,&x,&a,&y,&b);
    C(s==SOX_DSD_BAD_ARGUMENT&&!a&&!b&&y==-1.);
    lsx_rate_f64_destroy(p);
  }
  cfg.output_hz=44100;C(lsx_rate_f64_create_paced(&cfg,&p)==SOX_DSD_OK);
  a=b=1;C(lsx_rate_f64_process(p,&x,&a,&y,&b)==SOX_DSD_NEED_INPUT&&a==1&&b==1&&x==y);
  b=1;C(lsx_rate_f64_finish(p,1,&y,&b)==SOX_DSD_DONE&&!b);
  lsx_rate_f64_destroy(p);
  C(sox_quit()==SOX_SUCCESS);
  puts("PASS impossible extents, sticky error, ordinary identity");
  return 0;
}
