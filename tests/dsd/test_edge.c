/* Edge-continuation predictor: the AVX2 kernels (dsd_kernels_avx2.c:
 * autocorrelation, Levinson sum and update, extrapolation), the AVX-512F
 * extrapolation (dsd_kernels_avx512.c) and the aarch64 Advanced SIMD kernels
 * (dsd_edge_neon.c) must give results bit-identical to the scalar code. Each
 * prediction is run three times: SOX_DSD_KERNEL_FIR=scalar (scalar code),
 * =avx2 (AVX2 kernels where built and supported; Advanced SIMD on aarch64)
 * and the automatic selection (AVX-512F extrapolation too where available);
 * the outputs are compared byte for byte. Covers both predictors, both sides, history and
 * order lengths that are not multiples of 4, 16 or 256, and several patterns. */
#define _POSIX_C_SOURCE 200112L
#include "soxconfig.h"
#include "dsd_edge.h"
#include "dsd_kernels.h"
#if defined(__aarch64__) && defined(__ARM_NEON) && !defined(HAVE_DSD_EDGE_NEON)
#error "aarch64 edge test requires the NEON predictor"
#endif
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned long tests;
#define CHECK(cond) do { ++tests; if (!(cond)) { \
  fprintf(stderr, "edge test failure at line %d: %s\n", __LINE__, #cond); exit(1); \
} } while (0)

static uint64_t rng = 0x9e3779b97f4a7c15u;
static uint64_t next(void)
{
  rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17;
  return rng;
}

/* mode 0: scalar, 1: capped at AVX2 (aarch64: Advanced SIMD), 2: automatic selection */
static void select_mode(int mode)
{
  if (mode == 2) unsetenv("SOX_DSD_KERNEL_FIR");
  else setenv("SOX_DSD_KERNEL_FIR", mode ? "avx2" : "scalar", 1);
}

static int run_bits(const uint64_t *w, size_t n, lsx_dsd_edge_side side,
                    double *out, size_t nout, double *work, int mode)
{
  select_mode(mode);
  memset(out, 0, nout * sizeof(*out));
  return lsx_dsd_edge_predict_bits(w, n, side, out, nout, work);
}

static int run_f64(const double *x, size_t n, size_t stride, lsx_dsd_edge_side side,
                   double *out, size_t nout, double *work, int mode)
{
  select_mode(mode);
  memset(out, 0, nout * sizeof(*out));
  return lsx_dsd_edge_predict_f64(x, n, stride, side, out, nout, work);
}

int main(void)
{
  static const size_t nbits[] = {64, 65, 127, 300, 1001, 4097, 20000, 141120, 262144};
  static const size_t nouts[] = {1, 7, 4512, 24001};
  static const size_t npcm[] = {3, 5, 100, 4410, 19201};
  const size_t maxn = 262144, maxout = 24001;
  uint64_t *w = calloc(maxn / 64 + 1, sizeof(*w));
  double *x = malloc(2 * 19201 * sizeof(*x));
  double *a = malloc(maxout * sizeof(*a)), *b = malloc(maxout * sizeof(*b));
  int mode;
  double *work = malloc(lsx_dsd_edge_work_doubles(maxn, maxout) * sizeof(double));
  unsigned pattern, side, ni, oi;
  unsigned long identical = 0;
  size_t i;
  int simd = 0;
#if defined(HAVE_DSD_AVX2) && defined(__x86_64__)
  {
    const unsigned need = LSX_DSD_CPU_SSE2 | LSX_DSD_CPU_AVX1 | LSX_DSD_CPU_AVX2;
    const unsigned host = lsx_dsd_features_host();
    simd = (host & need) == need;
#if defined(HAVE_DSD_AVX512)
    if (simd && (host & (LSX_DSD_CPU_AVX512F | LSX_DSD_CPU_AVX512VL)) ==
        (LSX_DSD_CPU_AVX512F | LSX_DSD_CPU_AVX512VL))
      simd = 2;
#endif
  }
#elif defined(HAVE_DSD_EDGE_NEON)
  simd = 3;
#endif
  CHECK(w && x && a && b && work);
  for (pattern = 0; pattern < 3; ++pattern) {
    /* 0: random bits; 1: idle-like 0x69 run inside random; 2: slow drift */
    for (i = 0; i < maxn; ++i) {
      unsigned bit;
      if (pattern == 0) bit = (unsigned)(next() >> 63);
      else if (pattern == 1) bit = (i >= 1000 && i < 3000) ? (0x69u >> (7 - (i & 7))) & 1u
                                                          : (unsigned)(next() >> 63);
      else bit = (next() % 1000u) < 500u + (unsigned)(400.0 * sin((double)i * 1e-3));
      if (bit) w[i >> 6] |= UINT64_C(1) << (i & 63);
      else w[i >> 6] &= ~(UINT64_C(1) << (i & 63));
    }
    for (ni = 0; ni < sizeof(nbits) / sizeof(nbits[0]); ++ni)
      for (side = 0; side < 2; ++side)
        for (oi = 0; oi < sizeof(nouts) / sizeof(nouts[0]); ++oi) {
          const size_t n = nbits[ni], nout = nouts[oi];
          int ra, rb;
          if (n > 20000 && nout > 4512) continue; /* keep the run short */
          ra = run_bits(w, n, (lsx_dsd_edge_side)side, a, nout, work, 0);
          for (mode = 1; mode <= 2; ++mode) {
            rb = run_bits(w, n, (lsx_dsd_edge_side)side, b, nout, work, mode);
            CHECK(ra == rb);
            CHECK(memcmp(a, b, nout * sizeof(*a)) == 0);
          }
          ++identical;
        }
  }
  for (pattern = 0; pattern < 2; ++pattern) {
    for (i = 0; i < 2 * 19201; ++i)
      x[i] = pattern ? 0.3 * sin((double)i * 0.0711) + 1e-4 * ((double)(next() >> 11) * 0x1p-53 - 0.5)
                     : ((double)(next() >> 11) * 0x1p-53 - 0.5);
    for (ni = 0; ni < sizeof(npcm) / sizeof(npcm[0]); ++ni)
      for (side = 0; side < 2; ++side) {
        size_t stride;
        for (stride = 1; stride <= 2; ++stride) {
          const size_t n = npcm[ni], nout = 4411;
          const int ra = run_f64(x, n, stride, (lsx_dsd_edge_side)side, a, nout, work, 0);
          for (mode = 1; mode <= 2; ++mode) {
            const int rb = run_f64(x, n, stride, (lsx_dsd_edge_side)side, b, nout, work, mode);
            CHECK(ra == rb);
            CHECK(memcmp(a, b, nout * sizeof(*a)) == 0);
          }
          ++identical;
        }
      }
  }
  printf("edge predictor: %lu cases bit-identical, scalar vs %s (%lu checks) PASS\n",
         identical, simd == 3 ? "Advanced SIMD (NEON)"
                    : simd == 2 ? "AVX2 and AVX2 + AVX-512F" : simd ? "AVX2 (AVX-512F not available)"
                    : "automatic selection (AVX2 not available: scalar each time)", tests);
  free(w); free(x); free(a); free(b); free(work);
  return 0;
}
