#if defined(__GNUC__) && !defined(__clang__) && \
   (defined(__x86_64__) || defined(__i386__))
# pragma GCC push_options
# if defined(__x86_64__)
#  pragma GCC target ("arch=x86-64")
# else
#  pragma GCC target ("no-avx,no-fma")
# endif
# pragma GCC optimize ("fp-contract=off")
#endif
#include "sox_i.h"
#include "dsd_kernels.h"
#include "dsd_fir_batch.h"
#include <float.h>
#include <limits.h>
#include <math.h>

#define OUTWARDS 128u
#define OUTWARDS_TAPS 32u
#if defined(__clang__)
#pragma clang fp contract(off)
#endif

#if defined(__x86_64__) && defined(__GNUC__)
#include <immintrin.h>
#define RUN_X86 1

/* AVX without FMA: a multiply and an add stay two rounded operations. */
__attribute__((target("avx,no-fma")))
static size_t run_avx(const double *h, size_t taps, const double *s, size_t n, double *out)
{
  const size_t mid = taps / 2;
  size_t k, i;
  for (k = 0; k + 8 <= n; k += 8) {
    const double *a = s + k, *b = s + k + taps - 1;
    __m256d c = _mm256_broadcast_sd(h + mid);
    __m256d x = _mm256_mul_pd(c, _mm256_loadu_pd(a + mid));
    __m256d y = _mm256_mul_pd(c, _mm256_loadu_pd(a + mid + 4));
    for (i = 0; i < mid; ++i) {
      c = _mm256_broadcast_sd(h + i);
      x = _mm256_add_pd(x, _mm256_mul_pd(c, _mm256_add_pd(_mm256_loadu_pd(a + i), _mm256_loadu_pd(b - i))));
      y = _mm256_add_pd(y, _mm256_mul_pd(c, _mm256_add_pd(_mm256_loadu_pd(a + i + 4), _mm256_loadu_pd(b - i + 4))));
    }
    _mm256_storeu_pd(out + k, x);
    _mm256_storeu_pd(out + k + 4, y);
  }
  return k;
}

static size_t run_sse2(const double *h, size_t taps, const double *s, size_t n, double *out)
{
  const size_t mid = taps / 2;
  size_t k, i;
  for (k = 0; k + 4 <= n; k += 4) {
    const double *a = s + k, *b = s + k + taps - 1;
    __m128d c = _mm_set1_pd(h[mid]);
    __m128d x = _mm_mul_pd(c, _mm_loadu_pd(a + mid));
    __m128d y = _mm_mul_pd(c, _mm_loadu_pd(a + mid + 2));
    for (i = 0; i < mid; ++i) {
      c = _mm_set1_pd(h[i]);
      x = _mm_add_pd(x, _mm_mul_pd(c, _mm_add_pd(_mm_loadu_pd(a + i), _mm_loadu_pd(b - i))));
      y = _mm_add_pd(y, _mm_mul_pd(c, _mm_add_pd(_mm_loadu_pd(a + i + 2), _mm_loadu_pd(b - i + 2))));
    }
    _mm_storeu_pd(out + k, x);
    _mm_storeu_pd(out + k + 2, y);
  }
  return k;
}

/* e and o hold the even and odd samples from s. Windows advance by two
 * samples, so consecutive outputs read consecutive words of each. The center
 * tap 28 is even, the nonzero pairs (i, 56 - i) are odd. */
__attribute__((target("avx,no-fma")))
static size_t half_avx(const double *h, const double *e, const double *o, size_t n, double *out)
{
  size_t k;
  unsigned i;
  for (k = 0; k + 8 <= n; k += 8) {
    const double *a = o + k, *b = o + k + 27;
    __m256d c = _mm256_broadcast_sd(h + 28);
    __m256d x = _mm256_mul_pd(c, _mm256_loadu_pd(e + k + 14));
    __m256d y = _mm256_mul_pd(c, _mm256_loadu_pd(e + k + 18));
    for (i = 0; i < 14; ++i) {
      c = _mm256_broadcast_sd(h + 2 * i + 1);
      x = _mm256_add_pd(x, _mm256_mul_pd(c, _mm256_add_pd(_mm256_loadu_pd(a + i), _mm256_loadu_pd(b - i))));
      y = _mm256_add_pd(y, _mm256_mul_pd(c, _mm256_add_pd(_mm256_loadu_pd(a + i + 4), _mm256_loadu_pd(b - i + 4))));
    }
    _mm256_storeu_pd(out + k, x);
    _mm256_storeu_pd(out + k + 4, y);
  }
  return k;
}

static size_t half_sse2(const double *h, const double *e, const double *o, size_t n, double *out)
{
  size_t k;
  unsigned i;
  for (k = 0; k + 4 <= n; k += 4) {
    const double *a = o + k, *b = o + k + 27;
    __m128d c = _mm_set1_pd(h[28]);
    __m128d x = _mm_mul_pd(c, _mm_loadu_pd(e + k + 14));
    __m128d y = _mm_mul_pd(c, _mm_loadu_pd(e + k + 16));
    for (i = 0; i < 14; ++i) {
      c = _mm_set1_pd(h[2 * i + 1]);
      x = _mm_add_pd(x, _mm_mul_pd(c, _mm_add_pd(_mm_loadu_pd(a + i), _mm_loadu_pd(b - i))));
      y = _mm_add_pd(y, _mm_mul_pd(c, _mm_add_pd(_mm_loadu_pd(a + i + 2), _mm_loadu_pd(b - i + 2))));
    }
    _mm_storeu_pd(out + k, x);
    _mm_storeu_pd(out + k + 2, y);
  }
  return k;
}
#endif

int lsx_dsd_fir_run_avx(void)
{
#ifdef RUN_X86
  /* CPUID can be slow in a virtual machine; every thread finds the same. */
  static int known; /* 1: no, 2: yes */
  int v = __atomic_load_n(&known, __ATOMIC_RELAXED);
  if (!v) {
    v = lsx_dsd_features_host() & LSX_DSD_CPU_AVX1 ? 2 : 1;
    __atomic_store_n(&known, v, __ATOMIC_RELAXED);
  }
  return v == 2;
#else
  return 0;
#endif
}

#ifdef RUN_X86
__attribute__((target("avx")))
static size_t scale_avx(double *x, size_t n, double gain)
{
  const __m256d g = _mm256_set1_pd(gain);
  size_t k;
  for (k = 0; k + 8 <= n; k += 8) {
    _mm256_storeu_pd(x + k, _mm256_mul_pd(_mm256_loadu_pd(x + k), g));
    _mm256_storeu_pd(x + k + 4, _mm256_mul_pd(_mm256_loadu_pd(x + k + 4), g));
  }
  return k;
}
/* Returns the words done; *floor becomes infinite if one is a NaN. */
__attribute__((target("avx")))
static size_t max_avx(const double *x, size_t n, double *floor)
{
  const __m256d sign = _mm256_set1_pd(-0.);
  __m256d a = _mm256_set1_pd(*floor), b = a, bad = _mm256_setzero_pd();
  double lane[4];
  size_t k;
  for (k = 0; k + 8 <= n; k += 8) {
    const __m256d u = _mm256_loadu_pd(x + k), v = _mm256_loadu_pd(x + k + 4);
    a = _mm256_max_pd(a, _mm256_andnot_pd(sign, u));
    b = _mm256_max_pd(b, _mm256_andnot_pd(sign, v));
    bad = _mm256_or_pd(bad, _mm256_cmp_pd(u, v, _CMP_UNORD_Q));
  }
  _mm256_storeu_pd(lane, _mm256_max_pd(a, b));
  lane[0] = lane[0] > lane[1] ? lane[0] : lane[1];
  lane[2] = lane[2] > lane[3] ? lane[2] : lane[3];
  *floor = _mm256_movemask_pd(bad) ? INFINITY : lane[0] > lane[2] ? lane[0] : lane[2];
  return k;
}
#endif

void lsx_dsd_scale_run(double *x, size_t n, double gain)
{
  size_t k = 0;
#ifdef RUN_X86
  const __m128d g = _mm_set1_pd(gain);
  if (n >= 16 && lsx_dsd_fir_run_avx()) k = scale_avx(x, n, gain);
  for (; k + 4 <= n; k += 4) {
    _mm_storeu_pd(x + k, _mm_mul_pd(_mm_loadu_pd(x + k), g));
    _mm_storeu_pd(x + k + 2, _mm_mul_pd(_mm_loadu_pd(x + k + 2), g));
  }
#endif
  for (; k < n; ++k) x[k] *= gain;
}

double lsx_dsd_abs_max(const double *x, size_t n, double floor)
{
  size_t k = 0;
#ifdef RUN_X86
  const __m128d sign = _mm_set1_pd(-0.);
  __m128d a, b, bad = _mm_setzero_pd();
  double lane[2];
  if (n >= 16 && lsx_dsd_fir_run_avx()) {
    k = max_avx(x, n, &floor);
    if (!(floor <= DBL_MAX)) return INFINITY;
  }
  a = b = _mm_set1_pd(floor);
  for (; k + 4 <= n; k += 4) {
    const __m128d u = _mm_andnot_pd(sign, _mm_loadu_pd(x + k));
    const __m128d v = _mm_andnot_pd(sign, _mm_loadu_pd(x + k + 2));
    a = _mm_max_pd(a, u);
    b = _mm_max_pd(b, v);
    bad = _mm_or_pd(bad, _mm_cmpunord_pd(u, v)); /* a maximum can drop a NaN */
  }
  if (_mm_movemask_pd(bad)) return INFINITY;
  _mm_storeu_pd(lane, _mm_max_pd(a, b));
  floor = lane[0] > lane[1] ? lane[0] : lane[1];
#endif
  for (; k < n; ++k) {
    const double v = fabs(x[k]);
    if (!(v <= DBL_MAX)) return INFINITY;
    if (v > floor) floor = v;
  }
  return floor;
}


#ifdef RUN_X86
/* sum += c[j] * x[j], j ascending, for four outputs: the products of four
 * successive j are transposed, so that each addition is one vector. */
#define PRODUCTS(g) \
    p0 = _mm256_mul_pd(_mm256_loadu_pd(c[4 * g] + j), _mm256_loadu_pd(x[4 * g] + j)); \
    p1 = _mm256_mul_pd(_mm256_loadu_pd(c[4 * g + 1] + j), _mm256_loadu_pd(x[4 * g + 1] + j)); \
    p2 = _mm256_mul_pd(_mm256_loadu_pd(c[4 * g + 2] + j), _mm256_loadu_pd(x[4 * g + 2] + j)); \
    p3 = _mm256_mul_pd(_mm256_loadu_pd(c[4 * g + 3] + j), _mm256_loadu_pd(x[4 * g + 3] + j)); \
    q0 = _mm256_unpacklo_pd(p0, p1); q1 = _mm256_unpackhi_pd(p0, p1); \
    q2 = _mm256_unpacklo_pd(p2, p3); q3 = _mm256_unpackhi_pd(p2, p3); \
    s##g = _mm256_add_pd(s##g, _mm256_permute2f128_pd(q0, q2, 0x20)); \
    s##g = _mm256_add_pd(s##g, _mm256_permute2f128_pd(q1, q3, 0x20)); \
    s##g = _mm256_add_pd(s##g, _mm256_permute2f128_pd(q0, q2, 0x31)); \
    s##g = _mm256_add_pd(s##g, _mm256_permute2f128_pd(q1, q3, 0x31));
__attribute__((target("avx,no-fma")))
static size_t dots_avx(const double *const *c, const double *const *x, unsigned n, double *out)
{
  __m256d s0 = _mm256_setzero_pd(), s1 = s0, s2 = s0, p0, p1, p2, p3, q0, q1, q2, q3;
  unsigned j, k;
  for (j = 0; j + 4 <= n; j += 4) {PRODUCTS(0) PRODUCTS(1) PRODUCTS(2)}
  _mm256_storeu_pd(out, s0);
  _mm256_storeu_pd(out + 4, s1);
  _mm256_storeu_pd(out + 8, s2);
  for (; j < n; ++j) for (k = 0; k < 12; ++k) out[k] += c[k][j] * x[k][j];
  return 12;
}
#undef PRODUCTS

/* The center times one half, then the pairs outwards. e, o: even and odd
 * words from the center of the first output on; o[-1] is just before it. */
__attribute__((target("avx,no-fma")))
static size_t outwards_avx(const double *h, unsigned taps, const double *e, const double *o,
    size_t n, double *out)
{
  const __m256d half = _mm256_set1_pd(.5);
  size_t k;
  unsigned j;
  for (k = 0; k + 8 <= n; k += 8) {
    __m256d x = _mm256_mul_pd(_mm256_loadu_pd(e + k), half);
    __m256d y = _mm256_mul_pd(_mm256_loadu_pd(e + k + 4), half);
    for (j = 0; j < taps; ++j) {
      const __m256d c = _mm256_broadcast_sd(h + j);
      const double *a = o + k - 1 - j, *b = o + k + j;
      x = _mm256_add_pd(x, _mm256_mul_pd(_mm256_add_pd(_mm256_loadu_pd(a), _mm256_loadu_pd(b)), c));
      y = _mm256_add_pd(y, _mm256_mul_pd(_mm256_add_pd(_mm256_loadu_pd(a + 4), _mm256_loadu_pd(b + 4)), c));
    }
    _mm256_storeu_pd(out + k, x);
    _mm256_storeu_pd(out + k + 4, y);
  }
  return k;
}
#endif

size_t lsx_dsd_poly_run(const double *coefs, unsigned n, unsigned phases, unsigned step,
    unsigned *at, const double *x, size_t inputs, double *out)
{
  size_t done = 0;
#ifdef RUN_X86
  const unsigned whole = step / phases, part = step % phases;
  size_t place = *at / phases;
  unsigned phase = *at % phases;
  if (!lsx_dsd_fir_run_avx()) return 0;
  for (;;) {
    const double *c[12], *v[12];
    const size_t place0 = place;
    const unsigned phase0 = phase;
    unsigned k;
    for (k = 0; k < 12 && place < inputs; ++k) {
      c[k] = coefs + (size_t)n * phase;
      v[k] = x + place;
      place += whole;
      phase += part;
      if (phase >= phases) {phase -= phases; ++place;}
    }
    if (k < 12) {
      if (place0 > (UINT_MAX - phase0) / phases) return 0; /* never with a FIFO */
      *at = (unsigned)place0 * phases + phase0;
      return done;
    }
    done += dots_avx(c, v, n, out + done);
  }
#else
  (void)coefs; (void)n; (void)phases; (void)step; (void)at; (void)x; (void)inputs; (void)out;
#endif
  return done;
}

size_t lsx_dsd_outwards_run(const double *h, unsigned taps, const double *x, size_t n, double *out)
{
  size_t done = 0;
#ifdef RUN_X86
  double e[OUTWARDS + 2], o[OUTWARDS + 2 * OUTWARDS_TAPS + 2];
  if (taps > OUTWARDS_TAPS || !lsx_dsd_fir_run_avx()) return 0;
  while (n - done >= 8) {
    const size_t m = min(n - done, (size_t)OUTWARDS) & ~(size_t)7;
    const double *from = x + 2 * done;
    size_t i;
    for (i = 0; i < m; ++i) e[i] = from[2 * i];
    from -= 2 * taps - 1;
    for (i = 0; i < m + 2 * taps - 1; ++i) o[i] = from[2 * i];
    done += outwards_avx(h, taps, e, o + taps, m, out + done);
  }
#else
  (void)h; (void)taps; (void)x; (void)n; (void)out;
#endif
  return done;
}

void lsx_dsd_fir_run(const double *h, size_t taps, const double *s, size_t n,
    double *out, int avx)
{
  size_t k = 0;
#ifdef RUN_X86
  if (avx) k = run_avx(h, taps, s, n, out);
  k += run_sse2(h, taps, s + k, n - k, out + k);
#else
  (void)avx;
#endif
  for (; k < n; ++k) out[k] = lsx_dsd_fir_scalar(h, taps, s + k, 0);
}

void lsx_dsd_fir_halfband57_run(const double *h, const double *s, size_t n,
    double *out, int avx)
{
  size_t k = 0;
#ifdef RUN_X86
  double e[LSX_DSD_FIR_RUN + 28], o[LSX_DSD_FIR_RUN + 28];
  if (n >= 4) {
    size_t i;
    for (i = 0; i + 1 < n + 27; i += 2) {
      const __m128d a = _mm_loadu_pd(s + 2 * i), b = _mm_loadu_pd(s + 2 * i + 2);
      _mm_storeu_pd(e + i, _mm_unpacklo_pd(a, b));
      _mm_storeu_pd(o + i, _mm_unpackhi_pd(a, b));
    }
    if (i < n + 27) {e[i] = s[2 * i]; o[i] = s[2 * i + 1];}
    if (avx) k = half_avx(h, e, o, n, out);
    k += half_sse2(h, e + k, o + k, n - k, out + k);
  }
#else
  (void)avx;
#endif
  for (; k < n; ++k) out[k] = lsx_dsd_fir_halfband57(h, s + 2 * k);
}
#if defined(__GNUC__) && !defined(__clang__) && \
   (defined(__x86_64__) || defined(__i386__))
# pragma GCC pop_options
#endif
