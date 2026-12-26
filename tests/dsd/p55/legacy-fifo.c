/* Exercise actual effect callbacks and observe their real finite SRC FIFOs.
 * No fabricated codec or allocator results; no speed measurement. */
#include "sox_i.h"
#include "pcmdsd.h"
#include "rate.c"
#include <inttypes.h>
#define C(x) do {if(!(x)){fprintf(stderr,"line %d: %s\n",__LINE__,#x);return 2;}}while(0)
static uint64_t max_source, max_interp;
static void observe_fifo(lsx_rate_f64_t *ctx)
{
  if(!ctx->identity) {
    uint64_t n=lsx_fifo_occupancy(&ctx->rate.stages[ctx->rate.num_stages].fifo);
    uint64_t *peak=ctx->output_hz==88200?&max_source:&max_interp;
    if(n>*peak)*peak=n;
  }
}
sox_dsd_status_t __wrap_lsx_rate_f64_process(lsx_rate_f64_t *ctx,
    const double *in,size_t *ni,double *out,size_t *no)
{
  sox_dsd_status_t rc=lsx_rate_f64_process(ctx,in,ni,out,no);
  observe_fifo(ctx);
  return rc;
}
sox_dsd_status_t __wrap_lsx_rate_f64_finish(lsx_rate_f64_t *ctx,
    uint64_t n,double *out,size_t *no)
{
  sox_dsd_status_t rc=lsx_rate_f64_finish(ctx,n,out,no);
  observe_fifo(ctx);
  return rc;
}
int main(int argc,char **argv)
{
  C(argc==3);
  unsigned rate=atoi(argv[1]);
  sox_effect_t e={0};lsx_pcmdsd_private p={0};
  sox_sample_t in[256],out[512];
  e.priv=&p;e.flows=1;e.in_signal.rate=rate;e.in_signal.channels=1;
  p.options.rate_hz=2822400;p.options.reference=LSX_DSD_REF_PCM;
  p.options.encode=LSX_DSD_ENCODE_MASTERING;p.options.clip=LSX_DSD_CLIP_ERROR;
  p.options.headroom=LSX_DSD_HEADROOM_NONE;
  C(lsx_pcmdsd_start(&e)==SOX_SUCCESS);
  FILE *f=fopen(argv[2],"wb");C(f);
  size_t used=0,produced=0;
  const size_t total=rate==11025?16384:256;
  while(used<total){
    size_t n=min(total-used,array_length(in)),m=array_length(out);
    for(size_t i=0;i<n;++i)in[i]=((int)((used+i)*13%31)-15)*1000000;
    C(lsx_pcmdsd_flow(&e,in,out,&n,&m)==SOX_SUCCESS);
    C(n||m);C(fwrite(out,sizeof(*out),m,f)==m);used+=n;produced+=m;
  }
  int status;
  do {
    size_t m=array_length(out);
    status=lsx_pcmdsd_drain(&e,out,&m);
    C(status==SOX_SUCCESS || status==SOX_EOF);
    C(fwrite(out,sizeof(*out),m,f)==m);produced+=m;
    if(status==SOX_SUCCESS)C(m);
  }while(status==SOX_SUCCESS);
  uint64_t expected;
  C(lsx_dsd_count_convert(total,rate,2822400,&expected) && produced==expected);
  C(!fclose(f));C(lsx_pcmdsd_stop(&e)==SOX_SUCCESS);
  printf("rate=%u input=%zu output=%zu source_fifo_peak=%"PRIu64" interp_fifo_peak=%"PRIu64"\n",rate,used,produced,max_source,max_interp);
  /* For 8x, 128 new frames per admission plus a generous DFT reserve.
   * This is a regression threshold for this fixture, not a universal cap. */
  return (rate==11025 && max_source>16384) || (rate==1000 && max_source>8192)?1:0;
}
