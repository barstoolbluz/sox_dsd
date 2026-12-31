/* Four blocks at a time. Compiled with AVX2, without FMA. */
#include "../rate_lanes.h"
#include <immintrin.h>
#include <math.h>
#define LANES 4
#ifndef LANES_FN
#define LANES_FN static void
#endif
typedef __m256d V;

/* a[i]: word i of the windows in + 0, 1, 2 and 3 * hop. n % 4 is 0. */
static void gather(const double *in,size_t hop,size_t n,V *a)
{
  size_t i;
  for (i=0;i<n;i+=4) {
    const V p=_mm256_loadu_pd(in+i),q=_mm256_loadu_pd(in+hop+i),
      r=_mm256_loadu_pd(in+2*hop+i),s=_mm256_loadu_pd(in+3*hop+i);
    const V a0=_mm256_unpacklo_pd(p,q),a1=_mm256_unpackhi_pd(p,q),
      a2=_mm256_unpacklo_pd(r,s),a3=_mm256_unpackhi_pd(r,s);
    a[i]=_mm256_permute2f128_pd(a0,a2,0x20);a[i+1]=_mm256_permute2f128_pd(a1,a3,0x20);
    a[i+2]=_mm256_permute2f128_pd(a0,a2,0x31);a[i+3]=_mm256_permute2f128_pd(a1,a3,0x31);
  }
}
/* n % 4 is 0. */
static void scatter(const V *a,size_t n,double gain,double *out,double *top)
{
  const V g=_mm256_set1_pd(gain),sign=_mm256_set1_pd(-0.);
  V m=_mm256_setzero_pd(),nan=m;
  size_t i;
  for (i=0;i<n;i+=4) {
    const V p=a[i]*g,q=a[i+1]*g,r=a[i+2]*g,s=a[i+3]*g;
    const V a0=_mm256_unpacklo_pd(p,q),a1=_mm256_unpackhi_pd(p,q),
      a2=_mm256_unpacklo_pd(r,s),a3=_mm256_unpackhi_pd(r,s);
    m=_mm256_max_pd(_mm256_max_pd(_mm256_andnot_pd(sign,p),_mm256_andnot_pd(sign,q)),
        _mm256_max_pd(_mm256_max_pd(_mm256_andnot_pd(sign,r),_mm256_andnot_pd(sign,s)),m));
    /* a maximum can drop a NaN */
    nan=_mm256_or_pd(nan,_mm256_or_pd(_mm256_cmp_pd(p,q,_CMP_UNORD_Q),_mm256_cmp_pd(r,s,_CMP_UNORD_Q)));
    _mm256_storeu_pd(out+i,_mm256_permute2f128_pd(a0,a2,0x20));
    _mm256_storeu_pd(out+n+i,_mm256_permute2f128_pd(a1,a3,0x20));
    _mm256_storeu_pd(out+2*n+i,_mm256_permute2f128_pd(a0,a2,0x31));
    _mm256_storeu_pd(out+3*n+i,_mm256_permute2f128_pd(a1,a3,0x31));
  }
  _mm256_storeu_pd(top,_mm256_blendv_pd(m,_mm256_set1_pd(HUGE_VAL),nan));
}
#include "blocks.inc"

void lsx_rate_lanes_avx2(const lsx_rate_lanes_job *job,double *top)
{
  /* 32-byte alignment inside the caller's allowance */
  const size_t off=(32-((uintptr_t)job->work&31))&31;
  blocks(job,(V *)(void *)((char *)job->work+off),top);
}
