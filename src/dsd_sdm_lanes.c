/* Tier selection and decision statistics for sdm_lanes/. */
#include "dsd_sdm_lanes.h"
#include "dsd_kernels.h"
#include <stdlib.h>
#include <string.h>


#ifdef SDM_LANES_X86
#include <emmintrin.h>
#define TABLE(t,...) {lsx_sdm_lanes_##t##_dsd64,lsx_sdm_lanes_##t##_dsd128, \
  lsx_sdm_lanes_##t##_dsd256,lsx_sdm_lanes_##t##_dsd1024,__VA_ARGS__}
static const lsx_sdm_lanes avx2=TABLE(avx2,NULL,NULL,NULL),
  avx512=TABLE(avx512,lsx_sdm_lanes_avx512_dsd64_mono,lsx_sdm_lanes_avx512_dsd128_mono,
      lsx_sdm_lanes_avx512_dsd1024_mono);

const lsx_sdm_lanes *lsx_sdm_lanes_select(void)
{
  const char *force=getenv("SOX_DSD_SDM_LANES");
  const unsigned f=lsx_dsd_features_host();
  if (force && !strcmp(force,"0")) return NULL;
  if (!(f&LSX_DSD_CPU_AVX2)) return NULL;
  if ((!force || strcmp(force,"avx2")) && (f&LSX_DSD_CPU_AVX512F) &&
      __builtin_cpu_supports("avx512vl") && __builtin_cpu_supports("avx512dq")) return &avx512;
  return &avx2;
}
#else
const lsx_sdm_lanes *lsx_sdm_lanes_select(void) {return NULL;}
#endif

static unsigned ones(uint32_t x)
{
  x-=(x>>1)&0x55555555u;x=(x&0x33333333u)+((x>>2)&0x33333333u);
  return (((x+(x>>4))&0x0f0f0f0fu)*0x01010101u)>>24;
}

void lsx_sdm_lanes_population(uint32_t before,const uint64_t *w,size_t n,
    unsigned *least,unsigned *most)
{
  unsigned count=ones(before&0xfffffffu),lo=28,hi=0;
  uint64_t past=before&0xfffffffu; /* the latest decisions, in the low bits */
  size_t i=0;
#ifdef SDM_LANES_X86
  __m128i a=_mm_set1_epi8(28),b=_mm_setzero_si128();
  static int wide; /* 1: no, 2: AVX-512BW and what the tier needs */
  int v=__atomic_load_n(&wide,__ATOMIC_RELAXED);
  if (!v) {
    v=(lsx_dsd_features_host()&LSX_DSD_CPU_AVX512F) && __builtin_cpu_supports("avx512bw")?2:1;
    __atomic_store_n(&wide,v,__ATOMIC_RELAXED);
  }
  if (v==2) {
    lsx_sdm_lanes_avx512_population(&past,w,n/64,&count,&lo,&hi);
    i=n/64*64;w+=2*(n/64);
  }
  for (;n-i>=64;i+=64,w+=2) {
    /* Bytes of ones among the first 1..8 decisions of a byte: spread the
     * bits, then a running sum. leave: decisions that leave the window. */
    const __m128i bit=_mm_set1_epi64x(INT64_C(0x0102040810204080));
    const uint64_t enter=*w,leave=past<<36|enter>>28;
    unsigned k;
    for (k=0;k<64;k+=16) {
      const __m128i e=_mm_set_epi64x((int64_t)((enter>>(48-k)&255u)*UINT64_C(0x0101010101010101)),
          (int64_t)((enter>>(56-k)&255u)*UINT64_C(0x0101010101010101)));
      const __m128i l=_mm_set_epi64x((int64_t)((leave>>(48-k)&255u)*UINT64_C(0x0101010101010101)),
          (int64_t)((leave>>(56-k)&255u)*UINT64_C(0x0101010101010101)));
      /* +1 for a one that enters, -1 for a one that leaves */
      __m128i d=_mm_sub_epi8(_mm_cmpeq_epi8(_mm_and_si128(l,bit),bit),_mm_cmpeq_epi8(_mm_and_si128(e,bit),bit));
      d=_mm_add_epi8(d,_mm_slli_si128(d,1));d=_mm_add_epi8(d,_mm_slli_si128(d,2));
      d=_mm_add_epi8(d,_mm_slli_si128(d,4));d=_mm_add_epi8(d,_mm_slli_si128(d,8));
      d=_mm_add_epi8(d,_mm_set1_epi8((char)count));
      a=_mm_min_epu8(a,d);b=_mm_max_epu8(b,d);
      count=(unsigned)_mm_extract_epi16(d,7)>>8;
    }
    past=enter;
  }
  a=_mm_min_epu8(a,_mm_srli_si128(a,8));a=_mm_min_epu8(a,_mm_srli_si128(a,4));
  a=_mm_min_epu8(a,_mm_srli_si128(a,2));a=_mm_min_epu8(a,_mm_srli_si128(a,1));
  b=_mm_max_epu8(b,_mm_srli_si128(b,8));b=_mm_max_epu8(b,_mm_srli_si128(b,4));
  b=_mm_max_epu8(b,_mm_srli_si128(b,2));b=_mm_max_epu8(b,_mm_srli_si128(b,1));
  if (v!=2) {lo=(unsigned)_mm_cvtsi128_si32(a)&255u;hi=(unsigned)_mm_cvtsi128_si32(b)&255u;}
#endif
  for (;i<n;++i) {
    const unsigned enter=(unsigned)(w[0]>>(63-i%64))&1u;
    count+=enter-((unsigned)(past>>27)&1u);
    past=past<<1|enter;
    if (count<lo) lo=count;
    if (count>hi) hi=count;
    if (i%64==63) w+=2;
  }
  *least=lo;*most=hi;
}
