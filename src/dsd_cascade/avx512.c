/* AVX-512F, without FMA. */
#include "../dsd_cascade.h"
#include <immintrin.h>
#define V __m512d
#define L 8u
#define LOAD(p) _mm512_load_pd(p)
#define LOADU(p) _mm512_loadu_pd(p)
#define STORE(p,v) _mm512_store_pd(p,v)
#define STOREU(p,v) _mm512_storeu_pd(p,v)
#define SET1(x) _mm512_set1_pd(x)
#define ZERO _mm512_setzero_pd()
#define ADD(a,b) _mm512_add_pd(a,b)
#define SUB(a,b) _mm512_sub_pd(a,b)
#define MUL(a,b) _mm512_mul_pd(a,b)
#define INT(a) _mm512_castpd_si512(a)
#define PD(a) _mm512_castsi512_pd(a)
#define AND(a,b) PD(_mm512_and_epi64(INT(a),INT(b)))
#define OR(a,b) PD(_mm512_or_epi64(INT(a),INT(b)))
/* c & ~(a ^ b) */
#define MEET(a,b,h) PD(_mm512_ternarylogic_epi64(INT(a),INT(b),INT(h),0x82))
#define NEGATIVE(x,part) PD(_mm512_maskz_set1_epi64((__mmask8)~(x),-1))
#define NAME(n) lsx_dsd_cascade_avx512_##n
#define lsx_dsd_cascade_avx512_table lsx_dsd_cascade_avx512
#include "kernels.inc"
