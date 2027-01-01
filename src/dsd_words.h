/* Eight native decisions per channel between packed bytes (first decision in
 * the least significant bit) and the one-word-per-decision form of the effects
 * graph, +SOX_SAMPLE_MAX for a one and -SOX_SAMPLE_MAX for a zero. */
#ifndef LSX_DSD_WORDS_H
#define LSX_DSD_WORDS_H
#include "sox_i.h"
#ifdef __SSE2__
#include <emmintrin.h>
#define LSX_DSD_WORDS_SSE2 1

static inline void lsx_dsd_words_store(__m128i bits,__m128i select,__m128i *lo)
{
  const __m128i zero=_mm_set1_epi32(-SOX_SAMPLE_MAX),flip=_mm_set1_epi32(SOX_SAMPLE_MAX^-SOX_SAMPLE_MAX);
  *lo=_mm_xor_si128(zero,_mm_and_si128(_mm_cmpeq_epi32(_mm_and_si128(bits,select),select),flip));
}
/* One byte to eight words. */
static inline void lsx_dsd_words_mono(unsigned a,sox_sample_t *out)
{
  const __m128i x=_mm_set1_epi32((int)a);
  __m128i v;
  lsx_dsd_words_store(x,_mm_setr_epi32(1,2,4,8),&v);_mm_storeu_si128((__m128i *)(void *)out,v);
  lsx_dsd_words_store(x,_mm_setr_epi32(16,32,64,128),&v);_mm_storeu_si128((__m128i *)(void *)(out+4),v);
}
/* One byte per channel to eight interleaved frames. */
static inline void lsx_dsd_words_stereo(unsigned a,unsigned b,sox_sample_t *out)
{
  const __m128i x=_mm_unpacklo_epi32(_mm_set1_epi32((int)a),_mm_set1_epi32((int)b));
  unsigned k;
  for (k=0;k<4;++k) {
    const int p=1<<2*k,q=2<<2*k;
    __m128i v;
    lsx_dsd_words_store(x,_mm_setr_epi32(p,p,q,q),&v);
    _mm_storeu_si128((__m128i *)(void *)(out+4*k),v);
  }
}
/* The same backward. *bad collects nonzero bits if a word has another value. */
static inline unsigned lsx_dsd_words_byte(__m128i lo,__m128i hi)
{
  return (~(unsigned)(_mm_movemask_ps(_mm_castsi128_ps(lo))|_mm_movemask_ps(_mm_castsi128_ps(hi))<<4))&255u;
}
static inline __m128i lsx_dsd_words_wrong(__m128i v)
{
  return _mm_andnot_si128(_mm_cmpeq_epi32(v,_mm_set1_epi32(-SOX_SAMPLE_MAX)),
      _mm_xor_si128(v,_mm_set1_epi32(SOX_SAMPLE_MAX)));
}
static inline unsigned lsx_dsd_words_mono_bits(const sox_sample_t *in,__m128i *bad)
{
  const __m128i lo=_mm_loadu_si128((const __m128i *)(const void *)in),
      hi=_mm_loadu_si128((const __m128i *)(const void *)(in+4));
  *bad=_mm_or_si128(*bad,_mm_or_si128(lsx_dsd_words_wrong(lo),lsx_dsd_words_wrong(hi)));
  return lsx_dsd_words_byte(lo,hi);
}
static inline void lsx_dsd_words_stereo_bits(const sox_sample_t *in,uint8_t *a,uint8_t *b,__m128i *bad)
{
  __m128 v[4];
  unsigned k;
  for (k=0;k<4;++k) {
    const __m128i x=_mm_loadu_si128((const __m128i *)(const void *)(in+4*k));
    *bad=_mm_or_si128(*bad,lsx_dsd_words_wrong(x));
    v[k]=_mm_castsi128_ps(x);
  }
  *a=(uint8_t)lsx_dsd_words_byte(_mm_castps_si128(_mm_shuffle_ps(v[0],v[1],0x88)),
      _mm_castps_si128(_mm_shuffle_ps(v[2],v[3],0x88)));
  *b=(uint8_t)lsx_dsd_words_byte(_mm_castps_si128(_mm_shuffle_ps(v[0],v[1],0xdd)),
      _mm_castps_si128(_mm_shuffle_ps(v[2],v[3],0xdd)));
}
static inline int lsx_dsd_words_any(__m128i bad)
{
  return _mm_movemask_epi8(_mm_cmpeq_epi32(bad,_mm_setzero_si128()))!=0xffff;
}
#endif
#endif
