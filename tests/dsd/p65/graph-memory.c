/* Real effects chain and legacy SDM allocation; only MemAvailable simulated. */
#include "sox_i.h"
#include "sdm.h"
#define CHECK(x) do {if (!(x)) {fprintf(stderr,"line %d: %s\n",__LINE__,#x);ok=0;}} while(0)
static int calls;
static int callback(sox_bool done UNUSED, void *data UNUSED) {++calls;return SOX_SUCCESS;}
static int chain_test(int low)
{
  int ok=1, rc;
  sox_signalinfo_t signal={48000,2,32,SOX_UNKNOWN_LEN,NULL};
  sox_effect_handler_t h={0};
  sox_effects_chain_t *chain;
  sox_effect_t *effect;
  uint64_t used;
  h.name="memory-test";h.flags=SOX_EFF_MCHAN;
  sox_globals.bufsiz=4096;
  chain=sox_create_effects_chain(NULL,NULL);
  effect=sox_create_effect(&h);
  if (sox_add_effect(chain,effect,&signal,&signal)!=SOX_SUCCESS) return 1;
  free(effect);
  h.flags=0;
  effect=sox_create_effect(&h);
  if (sox_add_effect(chain,effect,&signal,&signal)!=SOX_SUCCESS) return 1;
  free(effect);
  rc=sox_flow_effects(chain,callback,NULL);
  used=lsx_dsd_memory_used();
  if (low) {
    CHECK(rc==LSX_EFF_FATAL);CHECK(!calls);
  } else {
    CHECK(rc==SOX_SUCCESS);CHECK(calls>0);
    CHECK(used>=2*4096*sizeof(sox_sample_t));
  }
  sox_delete_effects_chain(chain);
  CHECK(!lsx_dsd_memory_used());
  printf("chain low=%d status=%d calls=%d retained=%" PRIu64 " %s\n",low,rc,calls,used,ok?"PASS":"FAIL");
  return !ok;
}
static int sdm_test(int low)
{
  int ok=1;
  size_t bytes=sdm_legacy_allocation_bytes();
  sdm_t *p=sdm_init(NULL,2822400,0,0,0);
  if (low) CHECK(!p);
  else {
    CHECK(p);
    CHECK(lsx_dsd_memory_used()==bytes);
  }
  if (p) sdm_close(p);
  CHECK(!lsx_dsd_memory_used());
  if (!low) {
    p=sdm_init("invalid-filter",2822400,0,0,0);
    CHECK(!p);if (p) sdm_close(p);
    CHECK(!lsx_dsd_memory_used());
  }
  printf("sdm low=%d allocation=%zu %s\n",low,bytes,ok?"PASS":"FAIL");
  return !ok;
}
int main(int argc,char **argv)
{
  int low;
  if(argc!=3)return 2;
  low=atoi(argv[2]);
  if(setenv("P63_MEM_KB",!strcmp(argv[1],"chain")?(low?"40":"64"):(low?"1":"65536"),1))return 2;
  lsx_dsd_memory_begin();
  return !strcmp(argv[1],"chain")?chain_test(low):sdm_test(low);
}
