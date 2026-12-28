/* Sigma-Delta modulator
 * Copyright (c) 2015 Mans Rullgard <mans@mansr.com>
 *
 * This library is free software; you can redistribute it and/or modify it
 * under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation; either version 2.1 of the License, or (at
 * your option) any later version.
 *
 * This library is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU Lesser
 * General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with this library; if not, write to the Free Software Foundation,
 * Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 */

#ifndef SOX_SDM_X86_H
#define SOX_SDM_X86_H

/* Keep the SSE2 recurrence in both normal per-sample loops: adding the
 * checked variant must not turn the unchecked path into a function call. */
#if defined(__GNUC__) || defined(__clang__)
#define SDM_FORCE_INLINE inline __attribute__((always_inline))
#else
#define SDM_FORCE_INLINE inline
#endif

/* The legacy encoder has one bitstream contract: the SSE2 recurrence and
 * reduction order used by the 1.0.2 default build. Do not dispatch to an AVX
 * reduction based on the compiler's -march setting: its trellis decisions
 * differ even with FMA contraction disabled. The independent DSD kernel
 * dispatch remains free to select AVX1/2/512 for other encoders.
 * The recurrence is written with the two-lane operations below: SSE2
 * intrinsics where SSE2 exists, else the same operations in portable C, one
 * binary64 operation per lane, so that every CPU that evaluates binary64
 * without excess precision (aarch64 included; not i386 with x87 math)
 * writes the contract bitstream. Until 1.1.4, CPUs without SSE2 ran a
 * scalar recurrence with another summation order and wrote other bits. */
#if defined(__SSE2__) || defined(_M_X64) || \
  (defined(_M_IX86_FP) && _M_IX86_FP >= 2)

#include <emmintrin.h>

typedef __m128d sdm_v2d;
#define V2_LOAD(p) _mm_load_pd(p)
#define V2_LOAD1(p) _mm_load1_pd(p)
#define V2_STORE(p, v) _mm_store_pd(p, v)
#define V2_STOREL(p, v) _mm_storel_pd(p, v)
#define V2_STOREH(p, v) _mm_storeh_pd(p, v)
#define V2_SET1(x) _mm_set1_pd(x)
#define V2_SET_LO(x) _mm_set_sd(x)
#define V2_ADD(a, b) _mm_add_pd(a, b)
#define V2_SUB(a, b) _mm_sub_pd(a, b)
#define V2_MUL(a, b) _mm_mul_pd(a, b)
#define V2_LO(v) _mm_cvtsd_f64(v)
#define V2_HI_LO(a, b) _mm_shuffle_pd(a, b, 1) /* lanes a.hi, b.lo */
#define SWAPHL(x) \
  _mm_castsi128_pd(_mm_shuffle_epi32(_mm_castpd_si128(x), 0x4e))

#else

typedef struct { double lo, hi; } sdm_v2d;
static SDM_FORCE_INLINE sdm_v2d sdm_v2(double lo, double hi)
{ sdm_v2d r; r.lo = lo; r.hi = hi; return r; }
static SDM_FORCE_INLINE void sdm_v2_store(double *p, sdm_v2d v)
{ p[0] = v.lo; p[1] = v.hi; }
static SDM_FORCE_INLINE sdm_v2d sdm_v2_add(sdm_v2d a, sdm_v2d b)
{ return sdm_v2(a.lo + b.lo, a.hi + b.hi); }
static SDM_FORCE_INLINE sdm_v2d sdm_v2_sub(sdm_v2d a, sdm_v2d b)
{ return sdm_v2(a.lo - b.lo, a.hi - b.hi); }
static SDM_FORCE_INLINE sdm_v2d sdm_v2_mul(sdm_v2d a, sdm_v2d b)
{ return sdm_v2(a.lo * b.lo, a.hi * b.hi); }
#define V2_LOAD(p) sdm_v2((p)[0], (p)[1])
#define V2_LOAD1(p) sdm_v2(*(p), *(p))
#define V2_STORE(p, v) sdm_v2_store(p, v)
#define V2_STOREL(p, v) (*(p) = (v).lo)
#define V2_STOREH(p, v) (*(p) = (v).hi)
#define V2_SET1(x) sdm_v2(x, x)
#define V2_SET_LO(x) sdm_v2(x, 0.0)
#define V2_ADD(a, b) sdm_v2_add(a, b)
#define V2_SUB(a, b) sdm_v2_sub(a, b)
#define V2_MUL(a, b) sdm_v2_mul(a, b)
#define V2_LO(v) ((v).lo)
#define V2_HI_LO(a, b) sdm_v2((a).hi, (b).lo)
#define SWAPHL(x) sdm_v2((x).hi, (x).lo)

#endif

/* Share the exact SSE2 recurrence (two-lane operations) between the single-sample entrypoints
 * and the normal, register-resident buffer loop. Arithmetic order unchanged. */
#define SDM_RECURRENCE_SSE2(s0, s1, s2, s3, g, x) do {         \
    sdm_v2d tx, t0, t1, t2, t3;                                 \
    sdm_v2d sx;                                                 \
                                                                \
    sx = V2_SET1(x);                                        \
    tx = V2_HI_LO(sx, s0);                             \
    t0 = V2_HI_LO(s0, s1);                             \
    t1 = V2_HI_LO(s1, s2);                             \
    t2 = V2_HI_LO(s2, s3);                             \
    t3 = V2_HI_LO(s3, s3);                             \
                                                                \
    s0 = V2_ADD(s0, tx);                                    \
    s1 = V2_ADD(s1, t0);                                    \
    s2 = V2_ADD(s2, t1);                                    \
    s3 = V2_ADD(s3, t2);                                    \
                                                                \
    s0 = V2_SUB(s0, V2_MUL(t0, V2_LOAD(g)));        \
    s1 = V2_SUB(s1, V2_MUL(t1, V2_LOAD(g + 2)));    \
    s2 = V2_SUB(s2, V2_MUL(t2, V2_LOAD(g + 4)));    \
    s3 = V2_SUB(s3, V2_MUL(t3, V2_LOAD(g + 6)));    \
  } while (0)

#define SDM_FILTER_SSE2(s0, s1, s2, s3, src, x) do {            \
    s0 = V2_LOAD(src);                                      \
    s1 = V2_LOAD(src + 2);                                  \
    s2 = V2_LOAD(src + 4);                                  \
    s3 = V2_LOAD(src + 6);                                  \
    SDM_RECURRENCE_SSE2(s0, s1, s2, s3, g, x);                 \
  } while (0)

#define sdm_filter_calc sdm_filter_calc_sse2
static SDM_FORCE_INLINE double sdm_filter_calc_sse2(const double *src, double *dst,
                                   const sdm_filter_t *f,
                                   double x, double y)
{
  const double *a = f->a;
  const double *g = f->g;
  sdm_v2d s0, s1, s2, s3;
  sdm_v2d v0, v1;

  SDM_FILTER_SSE2(s0, s1, s2, s3, src, x - y);

  V2_STORE(dst,     s0);
  V2_STORE(dst + 2, s1);
  V2_STORE(dst + 4, s2);
  V2_STORE(dst + 6, s3);

  v0 = V2_MUL(s0, V2_LOAD(a));
  v1 = V2_MUL(s1, V2_LOAD(a + 2));
  v0 = V2_ADD(v0, V2_MUL(s2, V2_LOAD(a + 4)));
  v1 = V2_ADD(v1, V2_MUL(s3, V2_LOAD(a + 6)));
  v0 = V2_ADD(v0, v1);
  v0 = V2_ADD(v0, SWAPHL(v0));

  return x + V2_LO(v0);
}

#define sdm_filter_calc2 sdm_filter_calc2_sse2
static void sdm_filter_calc2_sse2(sdm_state_t *src, sdm_state_t *dst,
                                  const sdm_filter_t *f, double x)
{
  const double *a = f->a;
  const double *g = f->g;
  sdm_v2d s0, s1, s2, s3;
  sdm_v2d v0, v1, v2, v3;
  sdm_v2d t0, t1;
  sdm_v2d a0;

  SDM_FILTER_SSE2(s0, s1, s2, s3, src->state, x);

  t1 = V2_SET_LO(1.0);
  t0 = V2_SUB(s0, t1);
  s0 = V2_ADD(s0, t1);

  V2_STORE(dst[0].state,     s0);
  V2_STORE(dst[0].state + 2, s1);
  V2_STORE(dst[0].state + 4, s2);
  V2_STORE(dst[0].state + 6, s3);

  V2_STORE(dst[1].state,     t0);
  V2_STORE(dst[1].state + 2, s1);
  V2_STORE(dst[1].state + 4, s2);
  V2_STORE(dst[1].state + 6, s3);

  a0 = V2_LOAD(a);
  v0 = V2_MUL(s0, a0);
  t0 = V2_MUL(t0, a0);
  v1 = V2_MUL(s1, V2_LOAD(a + 2));
  v2 = V2_MUL(s2, V2_LOAD(a + 4));
  v3 = V2_MUL(s3, V2_LOAD(a + 6));

  v1 = V2_ADD(v1, v2);
  v1 = V2_ADD(v1, v3);

  v0 = V2_ADD(v0, v1);
  t0 = V2_ADD(t0, v1);

  v0 = V2_ADD(v0, SWAPHL(t0));
  v0 = V2_ADD(v0, V2_SET1(x));

  v0 = V2_MUL(v0, v0);
  v0 = V2_ADD(v0, V2_LOAD1(&src->cost));

  V2_STOREL(&dst[0].cost, v0);
  V2_STOREH(&dst[1].cost, v0);
}


#undef SDM_FORCE_INLINE
#endif
