/* Include the CLI to exercise its static adapter/combiner entry points.
 * Observe only the ledger immediately before the real decoder constructor. */
#define main p65_unused_cli_main
#include "../../../src/sox_ng.c"
#undef main
static uint64_t before_decoder;
sox_dsd_status_t __real_sox_dsd_decoder_create(const sox_dsd_decode_options_t *,sox_dsd_decoder_t **);
sox_dsd_status_t __wrap_sox_dsd_decoder_create(const sox_dsd_decode_options_t *opt,sox_dsd_decoder_t **out)
{
  before_decoder=lsx_dsd_memory_used();
  return __real_sox_dsd_decoder_create(opt,out);
}
static int combiner_test(void)
{
  sox_format_t ft[2]={{0}};
  file_t f[2]={{0}}, *list[2]={&f[0],&f[1]};
  sox_effect_t eff={0};
  input_combiner_t z={0};
  int rc;
  files=list;input_count=2;combine_method=sox_mix;show_progress=sox_option_no;
  eff.priv=&z;sox_globals.bufsiz=4096;
  for (unsigned i=0;i<2;i++) {
    f[i].ft=&ft[i];f[i].filename="pcm";f[i].volume=1;f[i].replay_gain=HUGE_VAL;
    ft[i].signal.rate=48000;ft[i].signal.channels=2;ft[i].signal.length=1024;
  }
  if(setenv("P63_MEM_KB","28",1))return 2;
  lsx_dsd_memory_begin();
  rc=combiner_start(&eff);
  if(rc==SOX_SUCCESS)combiner_stop(&eff);
  printf("combiner status=%d ledger=%" PRIu64 "\n",rc,lsx_dsd_memory_used());
  return rc==SOX_SUCCESS || lsx_dsd_memory_used()!=0;
}
int main(int argc,char **argv UNUSED)
{
  if(argc>1)return combiner_test();
  sox_format_t ft={0};
  file_t f={0};
  size_t payload=sizeof(dsd_input_adapter_t)+2*(DSD_ADAPTER_NATIVE_FRAMES*sizeof(sox_sample_t)+DSD_ADAPTER_PCM_FRAMES*sizeof(double));
  ft.signal.rate=2822400;ft.signal.channels=2;ft.signal.length=32768;
  f.ft=&ft;f.filename="adapter-test";f.dsd_target_hz=88200;
  f.dsd_profile=LSX_DSD_PROFILE_MASTERING;
  if(setenv("P63_MEM_KB","65536",1))return 2;
  lsx_dsd_memory_begin();
  dsd_adapter_start(&f);
  if(!f.dsd_adapter)return 2;
  dsd_adapter_destroy(&f);
  printf("adapter payload=%zu before decoder=%" PRIu64 "\n",payload,before_decoder);
  return before_decoder<payload;
}
