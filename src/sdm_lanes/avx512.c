/* 256-bit vectors with the AVX-512VL/DQ forms and 32 registers; no FMA. */
#define LANES_AVX512
#define LANES_NAME(n) lsx_sdm_lanes_avx512_##n
#include "kernels.inc"
#include "mono.inc"

/* Byte 63 of a vector is the oldest decision of a word, byte 0 the latest:
 * the running sum goes from high to low bytes. */
#define LANES_DOWN(v,by) _mm512_maskz_shuffle_i64x2((__mmask8)(0xffu>>(2*(by))),v,v,(by)==1?0x39:0x4e)
__attribute__((target("avx512bw")))
void lsx_sdm_lanes_avx512_population(uint64_t *past,const uint64_t *w,size_t words,
    unsigned *count,unsigned *least,unsigned *most)
{
  const __m512i one=_mm512_set1_epi8(1);
  __m512i lo=_mm512_set1_epi8((char)*least),hi=_mm512_set1_epi8((char)*most);
  uint64_t before=*past;
  size_t i;
  for (i=0;i<words;++i,w+=2) {
    const uint64_t enter=*w,leave=before<<36|enter>>28;
    __m512i d=_mm512_sub_epi8(_mm512_maskz_mov_epi8(enter,one),_mm512_maskz_mov_epi8(leave,one)),t;
    d=_mm512_add_epi8(d,_mm512_bsrli_epi128(d,1));d=_mm512_add_epi8(d,_mm512_bsrli_epi128(d,2));
    d=_mm512_add_epi8(d,_mm512_bsrli_epi128(d,4));d=_mm512_add_epi8(d,_mm512_bsrli_epi128(d,8));
    t=_mm512_shuffle_epi8(d,_mm512_setzero_si512()); /* each lane's whole sum */
    t=_mm512_add_epi8(t,LANES_DOWN(t,1));t=_mm512_add_epi8(t,LANES_DOWN(t,2));
    d=_mm512_add_epi8(_mm512_add_epi8(d,LANES_DOWN(t,1)),_mm512_set1_epi8((char)*count));
    lo=_mm512_min_epu8(lo,d);hi=_mm512_max_epu8(hi,d);
    *count=(unsigned)_mm_cvtsi128_si32(_mm512_castsi512_si128(d))&255u;
    before=enter;
  }
  {
    /* the complement turns the maximum into a minimum of the same reduction */
    const __m512i u=_mm512_xor_si512(hi,_mm512_set1_epi8(-1));
    __m256i m=_mm256_min_epu8(_mm512_castsi512_si256(lo),_mm512_extracti64x4_epi64(lo,1));
    __m256i k=_mm256_min_epu8(_mm512_castsi512_si256(u),_mm512_extracti64x4_epi64(u,1));
    __m256i r=_mm256_min_epu8(_mm256_permute2x128_si256(m,k,0x20),_mm256_permute2x128_si256(m,k,0x31));
    __m128i l;
    r=_mm256_min_epu8(r,_mm256_srli_si256(r,8));r=_mm256_min_epu8(r,_mm256_srli_si256(r,4));
    r=_mm256_min_epu8(r,_mm256_srli_si256(r,2));r=_mm256_min_epu8(r,_mm256_srli_si256(r,1));
    l=_mm256_castsi256_si128(r);
    *least=(unsigned)_mm_cvtsi128_si32(l)&255u;
    l=_mm256_extracti128_si256(r,1);
    *most=~(unsigned)_mm_cvtsi128_si32(l)&255u;
  }
  *past=before;
}
