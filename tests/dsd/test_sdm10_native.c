/* Exercise the actual composite's native modulation entry point, without
 * passing already-native fixture words through the mastering SRC/FIR. */
#include "sox_i.h"
#include "pcmdsd.h"
#include <stdio.h>
#include <stdlib.h>
#include <inttypes.h>

int main(void)
{
  const lsx_pcmdsd_profile *profile=lsx_pcmdsd_profile_find_id(2822400,lsx_dsd_encode_id_SDM10);
  lsx_pcmdsd *p=NULL;
  double input[4096];
  sox_sample_t output[4096];
  int8_t bits[4096];
  size_t n,i;
  int rc=1;
  lsx_pcmdsd_report r;
  if (sox_init()!=SOX_SUCCESS) return 1;
  if (!profile || !profile->qualified ||
      lsx_pcmdsd_create_profile(2822400,profile,.5,0,1,0,&p)!=SOX_DSD_OK) goto end;
  while ((n=fread(input,sizeof(*input),array_length(input),stdin))) {
    if (lsx_pcmdsd_modulate(p,input,output,n)!=SOX_DSD_OK) goto end;
    for (i=0;i<n;++i) {
      if (output[i]!=SOX_SAMPLE_MAX && output[i]!=-SOX_SAMPLE_MAX) goto end;
      bits[i]=output[i]>0?1:-1;
    }
    if (fwrite(bits,sizeof(*bits),n,stdout)!=n) goto end;
  }
  if (ferror(stdin) || fflush(stdout) || lsx_pcmdsd_report_get(p,&r)!=SOX_DSD_OK) goto end;
  fprintf(stderr,"kernel=%s interventions=%" PRIu64 "\n",lsx_pcmdsd_kernel_name(p),r.sdm10_guard_interventions);
  rc=0;
end:
  lsx_pcmdsd_destroy(p);
  sox_quit();
  return rc;
}
