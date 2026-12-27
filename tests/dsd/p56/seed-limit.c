#include "sox_i.h"
#include "pcmdsd.h"
int __real_lsx_pcmdsd_start(sox_effect_t *);
int __wrap_lsx_pcmdsd_start(sox_effect_t *e)
{
  int rc=__real_lsx_pcmdsd_start(e);
  if(rc==SOX_SUCCESS)
    ((lsx_pcmdsd_private *)e->priv)->scan_frames=(uint64_t)e->in_signal.rate*24*3600-1;
  return rc;
}
