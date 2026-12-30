/* The public DSD planner rejects explicit low-level sdm after a DSD
 * decode before a lane exists. Instantiate the actual library lane at
 * the valid native PCM clock, using a minimal paired source descriptor,
 * and let the real sdm admission emit its -V4 class and -V3 report.
 * No sample flow or altered production routing is needed. */
#include "sox_ng.h"
#include "dsd.h"
#include <stdio.h>
#include <stdlib.h>
int main(void) {
  sox_encodinginfo_t encoding={0};
  sox_signalinfo_t signal={2822400,1,32,32,NULL};
  sox_effect_handler_t source={0};
  sox_effects_chain_t *chain;
  sox_effect_t *e;
  char *args[]={"-f","clans-4"};
  int rc=1;
  if (sox_init()!=SOX_SUCCESS) return 1;
  sox_globals.verbosity=4;
  encoding.encoding=SOX_ENCODING_SIGN2; encoding.bits_per_sample=32;
  chain=sox_create_effects_chain(&encoding,&encoding);
  lsx_dsd_lane_open(chain);
  source.name="input"; source.flags=SOX_EFF_MCHAN;
  e=sox_create_effect(&source);
  if(sox_add_effect(chain,e,&signal,&signal)!=SOX_SUCCESS) goto end;
  free(e); /* chain owns the instantiated source */
  e=sox_create_effect(sox_find_effect("sdm"));
  if(sox_effect_options(e,2,args)!=SOX_SUCCESS) { free(e->priv); free(e); goto end; }
  if(sox_add_effect(chain,e,&signal,&signal)!=SOX_SUCCESS) goto end;
  free(e); /* chain owns the wrapped effect */
  rc=0;
end:
  lsx_dsd_lane_close();
  sox_delete_effects_chain(chain);
  sox_quit();
  return rc;
}
