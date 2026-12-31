/* AVX2, without FMA. */
#include "../dsd_cascade.h"
#include <immintrin.h>
#define V __m256d
#define L 4u
#define LOAD(p) _mm256_load_pd(p)
#define LOADU(p) _mm256_loadu_pd(p)
#define STORE(p,v) _mm256_store_pd(p,v)
#define STOREU(p,v) _mm256_storeu_pd(p,v)
#define SET1(x) _mm256_set1_pd(x)
#define ZERO _mm256_setzero_pd()
#define ADD(a,b) _mm256_add_pd(a,b)
#define SUB(a,b) _mm256_sub_pd(a,b)
#define MUL(a,b) _mm256_mul_pd(a,b)
#define AND(a,b) _mm256_and_pd(a,b)
#define OR(a,b) _mm256_or_pd(a,b)
#define MEET(a,b,h) _mm256_andnot_pd(_mm256_xor_pd(a,b),h)
static inline __m256d negative(unsigned x,unsigned part)
{
  const __m256i bit=_mm256_setr_epi64x(1,2,4,8);
  return _mm256_castsi256_pd(_mm256_cmpeq_epi64(_mm256_and_si256(
      _mm256_set1_epi64x(x>>(4*part)),bit),_mm256_setzero_si256()));
}
#define NEGATIVE(x,part) negative(x,part)
#define NAME(n) lsx_dsd_cascade_avx2_##n
#define lsx_dsd_cascade_avx2_table lsx_dsd_cascade_avx2
#include "kernels.inc"
