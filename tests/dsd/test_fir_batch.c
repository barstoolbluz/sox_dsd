/* The block kernels of src/dsd_fir_batch.c give the scalar kernels' words. */
#include "sox_i.h"
#include "dsd_kernels.h"
#include "dsd_fir_batch.h"
#include <float.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_TAPS 257

static uint64_t state = 88172645463325252u;
static double noise(void)
{
  state ^= state << 13; state ^= state >> 7; state ^= state << 17;
  return (double)(int64_t)state / 9223372036854775808.;
}

int main(void)
{
  static const size_t taps[] = {3, 57, 61, 77, 81, 117, 153, 229, 257};
  double h[MAX_TAPS], want[LSX_DSD_FIR_RUN], got[LSX_DSD_FIR_RUN + 1];
  unsigned long compared = 0;
  size_t t, n, k;
  int avx, bad = 0;
  for (avx = 0; avx <= lsx_dsd_fir_run_avx(); ++avx)
    for (t = 0; t < sizeof(taps) / sizeof(*taps); ++t)
      for (n = 0; n <= LSX_DSD_FIR_RUN; n += n < 20 ? 1 : 59) {
        const size_t L = taps[t], half = 2 * n + 55, len = L + n - 1;
        /* Exact extents, so that an address checker sees any overread. */
        double *s = malloc((n ? len : 1) * sizeof(*s)), *z = malloc((n ? half : 1) * sizeof(*z));
        if (!s || !z) return 2;
        for (k = 0; k < L; ++k) h[k] = noise();
        for (k = 0; n && k < len; ++k) s[k] = noise();
        for (k = 0; k < n; ++k) want[k] = lsx_dsd_fir_scalar(h, L, s + k, 0);
        got[n] = 7;
        lsx_dsd_fir_run(h, L, s, n, got, avx);
        bad |= got[n] != 7 || memcmp(got, want, n * sizeof(*got)) != 0;
        if (L >= 57) {
          for (k = 0; n && k < half; ++k) z[k] = noise() < 0 ? -1. : 1.;
          for (k = 0; k < n; ++k) want[k] = lsx_dsd_fir_halfband57(h, z + 2 * k);
          got[n] = 7;
          lsx_dsd_fir_halfband57_run(h, z, n, got, avx);
          bad |= got[n] != 7 || memcmp(got, want, n * sizeof(*got)) != 0;
        }
        for (k = 0; k < n; ++k) {
          double top = .25;
          size_t j;
          for (j = 0; j < n; ++j) top = max(top, fabs(s[j]));
          bad |= lsx_dsd_abs_max(s, n, .25) != top;
          want[k] = s[k] * .7;
        }
        memcpy(got, s, n * sizeof(*got));
        lsx_dsd_scale_run(got, n, .7);
        bad |= memcmp(got, want, n * sizeof(*got)) != 0;
        for (k = 0; k < n; ++k) {
          const double keep = s[k];
          s[k] = k & 1 ? (double)NAN : -HUGE_VAL;
          bad |= lsx_dsd_abs_max(s, n, 0.) <= DBL_MAX;
          s[k] = keep;
        }
        compared += n;
        free(s); free(z);
        if (bad) {
          printf("FAIL FIR batch avx=%d taps=%zu n=%zu\n", avx, L, n);
          return 1;
        }
      }
  printf("PASS FIR batch: %lu outputs per kernel, AVX %s\n", compared,
      lsx_dsd_fir_run_avx() ? "tested" : "unavailable");
  return 0;
}
