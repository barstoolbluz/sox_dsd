/* Independent exhaustive synthetic feature/OS-state combinations.
 * Does not modify CPUID, XCR0, affinity, or execute simulated instructions. */
#include "dsd_kernels.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#define CHECK(x) do {if (!(x)) {fprintf(stderr,"line %d mask=%u state=%u mode=%u: %s\n",__LINE__,mask,state,mode,#x);return 1;}} while (0)
struct ctx {unsigned mask, mode, calls[3], xcalls; uint64_t xcr;};
static unsigned cp(void *v,unsigned l,unsigned s,unsigned r[4])
{
  struct ctx *c=v;
  if (s || (l!=0 && l!=1 && l!=7)) abort();
  r[0]=r[1]=r[2]=r[3]=0;
  if (l==0) {c->calls[0]++;r[0]=c->mode==1?0:c->mode==2?1:7;return c->mode!=3;}
  if (l==1) {c->calls[1]++;r[3]=(c->mask&1)?1u<<26:0;
    r[2]=((c->mask&2)?1u<<26:0)|((c->mask&4)?1u<<27:0)|
         ((c->mask&8)?1u<<28:0)|((c->mask&16)?1u<<12:0);
    return c->mode!=4;}
  c->calls[2]++;r[1]=((c->mask&32)?1u<<5:0)|
      ((c->mask&64)?1u<<16:0)|((c->mask&128)?1u<<31:0);
  return c->mode!=5;
}
static uint64_t xb(void *v,unsigned n)
{
  struct ctx *c=v;
  if (n || (c->mask&14)!=14 || c->mode==1 || c->mode==3 || c->mode==4) abort();
  ++c->xcalls;return c->xcr;
}
int main(void)
{
  unsigned mask,state,mode,rows=0;
  for (mask=0;mask<256;mask++) for (state=0;state<32;state++) for (mode=0;mode<7;mode++) {
    struct ctx c={mask,mode,{0,0,0},0,(state&3u)*2u+(state&28u)*8u};
    /* Map bits 2,3,4 to opmask/ZMM state bits 5,6,7. */
    const lsx_dsd_cpu_probe p={&c,cp,mode==6?NULL:xb};
    unsigned leaf1=mode!=1 && mode!=3 && mode!=4;
    unsigned guarded=leaf1 && (mask&14)==14 && mode!=6;
    unsigned ymm=guarded && (state&3)==3 && (mask&1);
    unsigned zmm=ymm && state==31;
    unsigned leaf7=mode!=2 && mode!=5;
    unsigned want=(leaf1 && (mask&1)?LSX_DSD_CPU_SSE2:0) |
      (ymm?LSX_DSD_CPU_AVX1:0) |
      (ymm && (mask&16)?LSX_DSD_CPU_FMA:0) |
      (ymm && leaf7 && (mask&32)?LSX_DSD_CPU_AVX2:0) |
      (zmm && leaf7 && (mask&64)?LSX_DSD_CPU_AVX512F:0) |
      (zmm && leaf7 && (mask&192)==192?LSX_DSD_CPU_AVX512VL:0);
    CHECK(lsx_dsd_features_probe(&p)==want);
    CHECK(c.xcalls==guarded);
    CHECK(c.calls[0]==1);
    CHECK(c.calls[1]==(mode!=1 && mode!=3));
    CHECK(c.calls[2]==(ymm && mode!=2 ? 1u+(unsigned)zmm:0));
    ++rows;
  }
  printf("PASS %u synthetic feature/OS-state combinations; exact callback counts; no simulated instruction executed\n",rows);
  return 0;
}
