#include "sox_i.h"
#include "dsd_f64.h"
#include <inttypes.h>
int main(int argc,char **argv)
{
  if(argc!=5)return 3;
  uint32_t src=(uint32_t)strtoul(argv[1],NULL,10),dst=(uint32_t)strtoul(argv[2],NULL,10);
  unsigned ch=(unsigned)strtoul(argv[3],NULL,10);
  if(sox_init()!=SOX_SUCCESS)return 3;
  lsx_dsd_f64_encoder e={0};
  sox_dsd_status_t rc=lsx_dsd_f64_encode_init_selected(&e,src,dst,ch,1.,1.,false,argv[4],0);
  printf("init=%d channels=%u planar=%d bits=%d\n",rc,e.channels,e.planar!=NULL,e.bits!=NULL);
  if (rc==SOX_DSD_OK) lsx_dsd_f64_encode_destroy(&e);
  else if(e.planar||e.bits) return 4;
  if(sox_quit()!=SOX_SUCCESS)return 3;
  return rc==SOX_DSD_OK?0:5;
}
