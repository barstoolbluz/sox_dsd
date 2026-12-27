/* Exact dry legacy planner, one actual job's two clock roles. */
#include <stdio.h>
#include <inttypes.h>
#include "rate-dry.c"
int main(int argc,char **argv)
{
  if(argc!=4)return 2;
  uint32_t in=(uint32_t)strtoul(argv[1],NULL,10),out=(uint32_t)strtoul(argv[2],NULL,10);
  unsigned minimum=atoi(argv[3]);
  if(!in||!out||minimum<8||minimum>16)return 2;
  sox_globals.log2_dft_min_size=minimum;
  rate_t p={0};rate_shared_t shared={0};uint64_t pad=65536;
  if(in!=out && (rate_init(&p,&shared,in,out,180./(20.*log10(2.))-1.,50.,95.,100.,
      rolloff_none,sox_false,sox_false,-1,400,sox_false,sox_true,0,1)!=SOX_SUCCESS ||
      !rate_f64_padding_limit(&p,&pad)))return 1;
  printf("plan %u %u %u %zu %zu %zu %zu %d %"PRIu64"\n",in,out,minimum,
      sizeof(lsx_rate_f64_t),sizeof(stage_t),sizeof(size_t),dry_poly_bytes,dry_poly_taps,pad);
  for(int k=0;k<p.num_stages;++k) {
    stage_t *s=&p.stages[k];
    uint64_t n=0,d=0,D=0,taps=0;
    const char *kind=NULL;
    if(s->fn==dft_stage_fn) {
      dft_filter_t *f=&shared.dft_filter[s->dft_filter_num];
      kind="dft";n=s->L;d=s->step.parts.integer>0?s->step.parts.integer:UINT64_C(1)<<-s->step.parts.integer;
      D=f->dft_length;taps=f->num_taps;
    } else {
      int half=0,rat=0;
      for(size_t i=0;i<array_length(half_firs);++i)if(s->fn==half_firs[i].fn)half=1;
      for(size_t i=0;i<array_length(poly_firs);++i)if(s->fn==poly_firs[i].interp[0].fn)rat=1;
      if(half){kind="half";n=1;d=2;}
      else if(rat){kind="poly";n=s->L;d=s->step.parts.integer;}
      else if(!s->use_hi_prec_clock && !s->exact_den){kind="poly";n=(uint64_t)s->L<<32;d=s->step.all;}
      else return 1;
    }
    if(!n||!d)return 1;
    /* DFT gain remains unreduced for the reserve recurrence. */
    printf("stage %s %"PRIu64" %"PRIu64" %zu %zu %"PRIu64" %"PRIu64" %d %d\n",
        kind,n,d,s->preload,s->pre_post,D,taps,s->remL,s->remM);
  }
  return 0;
}
