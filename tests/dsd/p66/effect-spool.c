/* Real anonymous tmpfs effect spools, synthetic PCM, simulated host budget. */
#include "sox_i.h"
#define CHECK(x) do {if (!(x)) {fprintf(stderr,"line %d: %s\n",__LINE__,#x);return 1;}} while (0)
int main(int argc,char **argv)
{
  sox_effect_t *e;
  sox_sample_t in[1024]={0},out[1024];
  size_t n,m;
  char *normal[]={"-n"};
  char *repeat[]={"1"};
  CHECK(argc==3);
  CHECK(!setenv("P66_RAW_MEM_KB","2097156",1));
  CHECK(sox_init()==SOX_SUCCESS);
  sox_globals.tmp_path=argv[2];
  lsx_dsd_memory_begin();
  e=sox_create_effect(sox_find_effect(argv[1]));CHECK(e);
  e->in_signal.rate=48000;e->in_signal.channels=1;
  e->in_signal.length=SOX_UNKNOWN_LEN;e->out_signal=e->in_signal;
  if (!strcmp(argv[1],"gain")) CHECK(sox_effect_options(e,1,normal)==SOX_SUCCESS);
  else if (!strcmp(argv[1],"repeat")) CHECK(sox_effect_options(e,1,repeat)==SOX_SUCCESS);
  else CHECK(sox_effect_options(e,0,NULL)==SOX_SUCCESS);
  CHECK(e->handler.start(e)==SOX_SUCCESS);
  n=m=1024;CHECK(e->handler.flow(e,in,out,&n,&m)==SOX_SUCCESS);
  CHECK(lsx_dsd_memory_used()==4096);
  n=m=1024;CHECK(e->handler.flow(e,in,out,&n,&m)==LSX_EFF_FATAL && !n && !m);
  n=m=1;CHECK(e->handler.flow(e,in,out,&n,&m)==LSX_EFF_FATAL && !n && !m);
  m=1024;CHECK(e->handler.drain(e,out,&m)==LSX_EFF_FATAL && !m);
  CHECK(e->handler.stop(e)!=SOX_SUCCESS);
  CHECK(!lsx_dsd_memory_used());
  free(e->priv);free(e);
  return 0;
}
