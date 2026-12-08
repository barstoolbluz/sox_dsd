/* Private finite binary64 DFT spectral product, two independent complex bins.
 * Caller retains DC, Nyquist and decimation endpoint arithmetic. No FMA. */
#ifndef LSX_R7_SPECTRAL_H
#define LSX_R7_SPECTRAL_H
#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
#include <immintrin.h>
#define LSX_R7_SPECTRAL_X86 1
__attribute__((target("avx2"))) static void r7_spectral_avx2(double *out,
    const double *coef, size_t end)
{
  size_t i=2;
  for (;i+3<end;i+=4) {
    __m256d x=_mm256_loadu_pd(out+i), h=_mm256_loadu_pd(coef+i);
    __m256d a=_mm256_mul_pd(_mm256_movedup_pd(h),x);
    __m256d b=_mm256_mul_pd(_mm256_permute_pd(h,15),_mm256_permute_pd(x,5));
    _mm256_storeu_pd(out+i,_mm256_addsub_pd(a,b));
  }
  for (;i<end;i+=2) {
    double t=out[i];
    out[i]=coef[i]*t-coef[i+1]*out[i+1];
    out[i+1]=coef[i+1]*t+coef[i]*out[i+1];
  }
}
#endif
#endif
