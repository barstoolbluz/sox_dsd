/* Observe actual FIFO capacity through all calls, including realloc overlap.
 * No seeded occupancy, no simulated callbacks. Synthetic PCM only. */
#include "sox_i.h"
#include "rate.c"
#include <inttypes.h>
static lsx_rate_f64_t *active;
static size_t peak,overlap;
static size_t live(void)
{
  size_t n=0;
  if(active && !active->identity)
    for(int j=0;j<=active->rate.num_stages;++j)n+=active->rate.stages[j].fifo.allocation;
  return n;
}
int __real_lsx_fifo_reserve_checked(fifo_t *,size_t,void **);
int __wrap_lsx_fifo_reserve_checked(fifo_t *f,size_t n,void **out)
{
  size_t old=f->allocation;
  int rc=__real_lsx_fifo_reserve_checked(f,n,out);
  if(active) {
    size_t bytes=live();
    if(bytes>peak)peak=bytes;
    if(f->allocation!=old && bytes+old>overlap)overlap=bytes+old;
  }
  return rc;
}
int main(int argc,char **argv)
{
  if(argc!=5)return 2;
  uint32_t in=atoi(argv[1]),out=atoi(argv[2]);unsigned min_dft=atoi(argv[3]);
  size_t frames=strtoul(argv[4],NULL,10),used=0;
  uint64_t expected=0,produced=0;
  lsx_rate_f64_config cfg={in,out,180.,95.,50};
  double x[128]={0},y[257];
  lsx_rate_f64_t *r=NULL;
  sox_globals.log2_dft_min_size=min_dft;
  if(!lsx_dsd_count_convert(frames,in,out,&expected) ||
      lsx_rate_f64_create_legacy_effect(&cfg,&r)!=SOX_DSD_OK)return 2;
  active=r;peak=overlap=live();
  while(used<frames) {
    size_t ni=min(frames-used,array_length(x)),no=array_length(y);
    sox_dsd_status_t rc=lsx_rate_f64_process(r,x,&ni,y,&no);
    if((rc!=SOX_DSD_NEED_INPUT && rc!=SOX_DSD_NEED_OUTPUT) || (!ni&&!no))return 2;
    used+=ni;produced+=no;
  }
  for(;;) {
    size_t no=array_length(y);
    sox_dsd_status_t rc=lsx_rate_f64_finish(r,expected,y,&no);
    produced+=no;
    if(rc==SOX_DSD_DONE)break;
    if(rc!=SOX_DSD_NEED_OUTPUT||!no)return 2;
  }
  printf("%u %u %u %zu %"PRIu64" %zu %zu\n",in,out,min_dft,frames,produced,peak,overlap);
  active=NULL;lsx_rate_f64_destroy(r);
  return produced!=expected;
}
