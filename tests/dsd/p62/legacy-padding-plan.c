/* Exact dry stage descriptors, using the production allowance function. */
#include <stdio.h>
#include <inttypes.h>
#include "rate-dry.c"
int main(int argc,char **argv)
{
  lsx_rate_f64_t c={0};
  uint64_t padding,target,accepted,old;
  if(argc!=6)return 2;
  c.input_hz=(uint32_t)strtoul(argv[1],NULL,10);
  c.output_hz=(uint32_t)strtoul(argv[2],NULL,10);
  sox_globals.log2_dft_min_size=(unsigned)strtoul(argv[3],NULL,10);
  accepted=strtoull(argv[4],NULL,10);target=strtoull(argv[5],NULL,10);
  c.paced=c.legacy_padding=1;c.padding_limit=65536;
  c.identity=c.input_hz==c.output_hz;
  if(!c.identity && (rate_init(&c.rate,&c.shared,c.input_hz,c.output_hz,
      180./(20.*log10(2.))-1.,50.,95.,100.,rolloff_none,sox_false,
      sox_false,-1,400,sox_false,sox_true,0,1)!=SOX_SUCCESS ||
      !rate_f64_padding_limit(&c.rate,&c.padding_limit)))return 2;
  old=c.padding_limit;
  if(!lsx_rate_f64_legacy_padding(&c,accepted,target,&padding))return 1;
  printf("%"PRIu64" %"PRIu64"\n",old,padding);
  return 0;
}
