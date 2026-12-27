/* Source-sized layout and planner memory; no codec or DSP execution. */
#include "sox_i.h"
#include "dsd.h"
#include "dsd_layout_i.h"
#define CHECK(x) do {if (!(x)) {fprintf(stderr,"line %d: %s\n",__LINE__,#x);return 1;}} while(0)
int main(void)
{
  lsx_dsd_input_spec in={0};lsx_dsd_plan_spec spec={0};lsx_dsd_plan plan={0};
  sox_dsd_layout_t *layout;
  char error[256];
  int ok=1;
  CHECK(!setenv("P63_MEM_KB","1",1));
  lsx_dsd_memory_begin();
  layout=sox_dsd_layout_new(2);
  CHECK(layout);
  ok &= lsx_dsd_memory_used()>=sizeof(*layout)+2*sizeof(layout->channel[0]);
  sox_dsd_layout_free(layout);
  ok &= !lsx_dsd_memory_used();
  layout=sox_dsd_layout_new(65535);
  ok &= !layout;
  sox_dsd_layout_free(layout);
  in.native_signal.rate=48000;in.native_signal.channels=2;
  in.encoding=SOX_ENCODING_SIGN2;in.input_volume=1;in.layout_known=1;
  spec.inputs=&in;spec.input_count=1;spec.policy.mode=LSX_DSD_MODE_AUTO;
  spec.output_pcm_capable=1;spec.fallback_encoding=SOX_ENCODING_SIGN2;spec.fallback_bits=24;
  spec.combine=LSX_DSD_COMBINE_SEQUENCE;spec.effect_chain_count=1;
  ok &= !lsx_dsd_plan_build(&spec,&plan,error,sizeof(error)) &&
      strstr(error,"out of memory allocating preflight plan")!=NULL;
  lsx_dsd_plan_free(&plan);
  ok &= !lsx_dsd_memory_used();
  printf("layout base=%zu channel=%zu input=%zu step=%zu planner/metadata cleanup: %s\n",
      sizeof(struct sox_dsd_layout),sizeof(sox_dsd_channel_info_t),
      sizeof(lsx_dsd_plan_input),sizeof(lsx_dsd_plan_step),ok?"PASS":"FAIL");
  return !ok;
}
