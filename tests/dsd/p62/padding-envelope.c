/* Dry exact legacy planner: check all low clocks at the largest DFT
 * minimum. No coefficient materialization, audio or timing. This is a
 * new allowance/support calculation, not a repeat of the old DSP tests. */
#include <stdio.h>
#include <inttypes.h>
#include "rate-dry.c"

typedef __uint128_t wide;

int main(int argc,char **argv)
{
  if(argc!=3)return 2;
  uint32_t dst=(uint32_t)strtoul(argv[1],NULL,10);
  uint32_t native=(uint32_t)strtoul(argv[2],NULL,10);
  uint64_t max_old=0,max_new=0;
  uint32_t old_at=0,new_at=0;
  sox_globals.log2_dft_min_size=16;
  for(uint32_t src=1;src<dst;++src) {
    lsx_rate_f64_t c={0};
    uint64_t padding,n,target;
    c.paced=c.legacy_padding=1;c.input_hz=src;c.output_hz=dst;
    if(rate_init(&c.rate,&c.shared,src,dst,180./(20.*log10(2.))-1.,
          50.,95.,100.,rolloff_none,sox_false,sox_false,-1,400,
          sox_false,sox_true,0,1)!=SOX_SUCCESS ||
        !rate_f64_padding_limit(&c.rate,&c.padding_limit))return 1;
    /* A count ceiling, not admission. The true job must also fit the
     * independent disk and memory bounds. Use the smallest native role
     * for each working clock to maximize the source extent. */
    wide max_n=(wide)UINT64_MAX*src/native;
    n=max_n>INT64_MAX?INT64_MAX:(uint64_t)max_n;
    target=(uint64_t)(((wide)n*dst+src-1)/src);
    if(!lsx_rate_f64_legacy_padding(&c,n,target,&padding)) {
      fprintf(stderr,"unrepresentable planner at %u -> %u\n",src,dst);
      return 1;
    }
    if(c.padding_limit>max_old){max_old=c.padding_limit;old_at=src;}
    if(padding>max_new){max_new=padding;new_at=src;}
  }
  printf("working=%u native=%u low rates=%u max_old_threshold=%"PRIu64
      " at=%u max_padding_at_count_ceiling=%"PRIu64" at=%u\n",
      dst,native,dst-1,max_old,old_at,max_new,new_at);
  return 0;
}
