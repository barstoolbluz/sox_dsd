/* Inject one physical surplus byte after the real native spool has been sealed. */
#include "dsd_f64.h"
#include <unistd.h>
pcm_f64_status __real_lsx_dsd_f64_spool_rewind(lsx_dsd_f64_spool *);
pcm_f64_status __wrap_lsx_dsd_f64_spool_rewind(lsx_dsd_f64_spool *s)
{
  unsigned char extra=0;
  pcm_f64_status rc=__real_lsx_dsd_f64_spool_rewind(s);
  if (rc==PCM_F64_OK &&
      pwrite(fileno(s->file),&extra,1,s->frames*s->channels*sizeof(double))!=1)
    return PCM_F64_IO;
  return rc;
}
