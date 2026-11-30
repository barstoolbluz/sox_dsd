/* Regression: the per-channel start sequence must unwind already started
 * flows when a later channel fails to allocate its encoder. */
#include "sox_ng.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static unsigned started, stopped, killed;
static int start(sox_effect_t *e)
{
  void **p=e->priv;
  if(e->flow==2)return SOX_EOF;
  *p=malloc(17);
  if(!*p)return SOX_EOF;
  ++started;return SOX_SUCCESS;
}
static int stop(sox_effect_t *e)
{
  void **p=e->priv;
  if(!*p)abort();
  free(*p);*p=NULL;++stopped;return SOX_SUCCESS;
}
static int kill(sox_effect_t *e)
{
  (void)e;++killed;return SOX_SUCCESS;
}
int main(void)
{
  sox_effect_handler_t h={0};sox_encodinginfo_t enc={0};
  sox_signalinfo_t in={0},out={0};sox_effects_chain_t *chain;sox_effect_t *effect;
  int rc;
  if(sox_init()!=SOX_SUCCESS)return 1;
  h.name="partial-start-test";h.start=start;h.stop=stop;h.kill=kill;h.priv_size=sizeof(void *);
  in.rate=out.rate=44100;in.channels=out.channels=4;in.precision=out.precision=32;
  chain=sox_create_effects_chain(&enc,&enc);effect=sox_create_effect(&h);
  rc=sox_add_effect(chain,effect,&in,&out);
  if(rc!=SOX_EOF || chain->length || started!=2 || stopped!=2 || killed!=1) {
    fprintf(stderr,"FAIL: rc=%d chain=%lu starts=%u stops=%u kills=%u\n",rc,(unsigned long)chain->length,started,stopped,killed);return 1;
  }
  sox_delete_effects_chain(chain);sox_quit();
  puts("PASS partial multichannel start unwind");return 0;
}
