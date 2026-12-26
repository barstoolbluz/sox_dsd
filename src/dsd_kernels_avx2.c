/* P12 AVX2 baseline: all AVX2-only operations are local to this isolated TU.
 * Four FIR output TIMES are independent; a normal SDM's eight coordinates
 * are parallel but its successive time samples are NEVER independent.
 * Compile with -mavx2 -mno-fma -ffp-contract=off -fno-lto. No FMA path. */
/* Automake appends user CFLAGS after the per-kernel flags. A global
 * -mavx or -march setting can otherwise disable this kernel's intrinsic
 * target, or turn an AVX1/SSE2 object into a wider-ISA/FMA object. The
 * function target is therefore set in the translation unit as well. */
#if defined(__GNUC__) && !defined(__clang__)
# pragma GCC push_options
# if defined(__x86_64__)
#  pragma GCC target ("arch=x86-64,avx2,no-avx512f,no-fma")
# else
#  pragma GCC target ("avx2,no-avx512f,no-fma")
# endif
# pragma GCC optimize ("fp-contract=off")
#endif

#include "sox_i.h"
#include "dsd_kernels.h"
#define LSX_SDM_ACCEPT_FINITE_V 1
#define LSX_SDM_INLINE_DECISION 1
#include "sdm_normal_commit_i.h"
#undef LSX_SDM_INLINE_DECISION
#undef LSX_SDM_ACCEPT_FINITE_V
#include "sdm_exact_vector_i.h"
#include "sdm_register_i.h"
#include <immintrin.h>
#include <math.h>

/* Four successive stride-two outputs read offsets [0,2,4,6].
 * An eight-element window is formed with two unaligned vector loads and a
 * FULL-WIDTH AVX2 vpermpd (not the AVX1 per-128-bit shuffle). The even
 * variant may read index 7, so only use it when index 7 is in the declared
 * caller span. The odd variant reads offsets [-1..6], selecting [1,3,5,7];
 * this avoids reading beyond the final tap on the right side of the FIR. */
static inline __m256d stride2_even(const double *p)
{
  __m256d lo = _mm256_loadu_pd(p);
  __m256d hi = _mm256_loadu_pd(p+4);
  return _mm256_permute4x64_pd(_mm256_unpacklo_pd(lo,hi), 0xd8);
}
static inline __m256d stride2_odd(const double *p)
{
  __m256d lo = _mm256_loadu_pd(p);
  __m256d hi = _mm256_loadu_pd(p+4);
  return _mm256_permute4x64_pd(_mm256_unpackhi_pd(lo,hi), 0xd8);
}

static inline __m256d at_four_times(const double *p,size_t tap,size_t stride)
{
  if (stride == 1) return _mm256_loadu_pd(p+tap);
  if (stride == 2) return stride2_even(p+tap);
  return _mm256_set_pd(p[3*stride+tap],p[2*stride+tap],
                       p[stride+tap],p[tap]);
}

static void fir_avx2_block(const double *h,size_t taps,const double *s,
    size_t frames,size_t stride,int halfband,double *out)
{
  size_t n=0,i,mid=taps/2;
  for (; frames-n >= 4; n+=4) {
    const double *p=s+n*stride;
    /* taps==1, stride==2: a full eight-element load would read index 7
     * although the declared input span ends at 6. Use four exact loads. */
    __m256d center = (stride==2 && taps==1)
      ? _mm256_set_pd(p[6],p[4],p[2],p[0])
      : at_four_times(p,mid,stride);
    __m256d acc=_mm256_mul_pd(_mm256_set1_pd(h[mid]),center);
    for (i=0;i<mid;++i) {
      __m256d left,right;
      size_t far=taps-1-i;
      if (halfband && h[i]==0.0) continue;
      left=at_four_times(p,i,stride);
      /* Rightmost tap plus lane 3 is the last legal element of input.
       * Form its stride-two vector from [far-1..far+6], never far+7. */
      right=(stride==2)?stride2_odd(p+far-1)
            :at_four_times(p,far,stride);
      acc=_mm256_add_pd(acc,_mm256_mul_pd(_mm256_set1_pd(h[i]),
                                          _mm256_add_pd(left,right)));
    }
    _mm256_storeu_pd(out+n,acc);
  }
  for (;n<frames;++n)
    out[n]=lsx_dsd_fir_scalar(h,taps,s+n*stride,halfband);
}

/* The decoder currently calls the direct single-output streaming FIR. Use
 * genuine full-width AVX2 lane reversal for its contiguous symmetric window
 * (no speculative over-read). Retain scalar half-band order as inherited. */
double lsx_dsd_fir_avx2_direct(const double *h,size_t taps,
    const double *s,int halfband)
{
  size_t i=0,mid=taps/2;
  double acc=h[mid]*s[mid],lanes[4];
  __m256d sums=_mm256_setzero_pd();
  if (halfband) return lsx_dsd_fir_scalar(h,taps,s,halfband);
  for (;i+4<=mid;i+=4) {
    __m256d left=_mm256_loadu_pd(s+i);
    __m256d right=_mm256_permute4x64_pd(
        _mm256_loadu_pd(s+taps-4-i),0x1b);
    sums=_mm256_add_pd(sums,_mm256_mul_pd(_mm256_loadu_pd(h+i),
                                         _mm256_add_pd(left,right)));
  }
  _mm256_storeu_pd(lanes,sums);
  acc+=lanes[0];acc+=lanes[1];acc+=lanes[2];acc+=lanes[3];
  for (;i<mid;++i) acc+=h[i]*(s[i]+s[taps-1-i]);
  return acc;
}

/* Normal SDM keeps order-seven/eight state in registers, vectorizes only
 * independent middle coordinates, and retains the first/terminal scalar
 * expressions and serial decision sum. No contraction is permitted. */

static int sdm_avx2_block(sdm_normal_t *s,const double *input,
    size_t frames,sox_sample_t *output,size_t *committed,
    const double bounds[8],unsigned *coordinate,
    double envelope,double *peak)
{
  const double *a,*g;
  unsigned order;
  size_t i;
  if (committed) *committed=0;
  if (!s || !s->profile || !committed || (frames && (!input || !output)) ||
      sdm_profile_coefficients(s->profile,&a,&g,&order) || order<4 || order>8)
    return -1;
#if defined(__i386__) || FLT_EVAL_METHOD != 0
  /* i386/x87 and excess-precision builds cannot promise SSE/AVX bitwise
   * equivalence to the scalar's extended intermediates. */
  return lsx_dsd_kernel_scalar.sdm_block(s,input,frames,output,committed,
                                          bounds,coordinate,envelope,peak);
#endif
  if (!frames) return 0;
  /* Register/monitor caching is valid only with disjoint object spans.
   * The scalar block also preserves legacy legal aliases and unusual FP
   * environments, including the sample-before-peak-load ordering. */
  if (!lsx_sdm_register_safe(s,input,frames,output,committed,bounds,
                             coordinate,peak,order))
    return lsx_dsd_kernel_scalar.sdm_block(s,input,frames,output,committed,
                                          bounds,coordinate,envelope,peak);
  if (order==7)
    return lsx_sdm_register7(s,input,frames,output,committed,bounds,
                              coordinate,envelope,peak,a,g);
  if (order==8)
    return lsx_sdm_register8(s,input,frames,output,committed,bounds,
                              coordinate,envelope,peak,a,g);
  for (i=0;i<frames;++i) {
    double *next=s->state[s->bank^1];
    double v;
    int bit,rc;
    if (!isfinite(input[i])) return lsx_sdm_normal_reject_nonfinite(s);
    if (peak && fabs(input[i])>*peak) *peak=fabs(input[i]);
    if (fabs(input[i])>envelope) return LSX_DSD_SDM_OVERLOAD;
    if (s->frames==UINT64_MAX) return LSX_DSD_SDM_FRAME_LIMIT;
    v=lsx_sdm_exact_vector_math(s->state[s->bank],next,a,g,order,input[i],s->previous_decision);
    /* A rare failed arithmetic step is recomputed with the original scalar
     * instructions to preserve its rejected-bank NaN payload. The original
     * acceptor only modifies three monitor fields before that rejection. */
    if (!isfinite(v))
      return sdm_normal_step_guarded(s,input[i],&bit,bounds,coordinate);
    {
      unsigned rejected_coordinate=0;
      /* isfinite(v) was checked above; therefore no active next[i] can
       * be nonfinite. Preserve first-failing-coordinate bounds order. */
      rc=lsx_sdm_normal_accept(s,input[i],v,order,&bit,bounds,
                                         &rejected_coordinate);
      if (rc==LSX_DSD_SDM_BOUNDS && coordinate)
        *coordinate=rejected_coordinate;
    }
    if (rc) return rc;
    output[i]=bit>0?SOX_SAMPLE_MAX:-SOX_SAMPLE_MAX;
    *committed=i+1;
  }
  return 0;
}

/* Edge prediction kernels (see dsd_kernels.h): one partial sum per lane. */
/* One block of the generic shape: [i, end) of lag k, lanes as the scalar code. */
static void edge_block1(const double *y, size_t i, size_t end, size_t k,
                        double *e, double *o)
{
  __m256d acc = _mm256_setzero_pd();
  double s[4];
  for (; i + 3 < end; i += 4)
    acc = _mm256_add_pd(acc, _mm256_mul_pd(_mm256_loadu_pd(y + i),
                                           _mm256_loadu_pd(y + i - k)));
  _mm256_storeu_pd(s, acc);
  for (; i < end; ++i) s[0] += y[i] * y[i - k];
  *e = s[0] + s[1];
  *o = s[2] + s[3];
}

/* Full block b of the lags k0 + l .. k0 + l + 7 (or + 3): the block data
 * y[256 b ..] is loaded once for all lags, and the accumulators are
 * independent chains. Each lag's own arithmetic is that of edge_block1. */
static inline void edge_store(__m256d a, double *e, double *o)
{
  double s[4];
  _mm256_storeu_pd(s, a);
  *e = s[0] + s[1];
  *o = s[2] + s[3];
}

static void edge_group8(const double *p0, const double *q0, double *e, double *o)
{
  __m256d a0 = _mm256_setzero_pd(), a1 = a0, a2 = a0, a3 = a0, a4 = a0, a5 = a0,
          a6 = a0, a7 = a0;
  size_t t;
  for (t = 0; t < 256u; t += 4) {
    const __m256d v = _mm256_loadu_pd(q0 + t);
    a0 = _mm256_add_pd(a0, _mm256_mul_pd(_mm256_loadu_pd(p0 + t), v));
    a1 = _mm256_add_pd(a1, _mm256_mul_pd(_mm256_loadu_pd(p0 + 1 + t), v));
    a2 = _mm256_add_pd(a2, _mm256_mul_pd(_mm256_loadu_pd(p0 + 2 + t), v));
    a3 = _mm256_add_pd(a3, _mm256_mul_pd(_mm256_loadu_pd(p0 + 3 + t), v));
    a4 = _mm256_add_pd(a4, _mm256_mul_pd(_mm256_loadu_pd(p0 + 4 + t), v));
    a5 = _mm256_add_pd(a5, _mm256_mul_pd(_mm256_loadu_pd(p0 + 5 + t), v));
    a6 = _mm256_add_pd(a6, _mm256_mul_pd(_mm256_loadu_pd(p0 + 6 + t), v));
    a7 = _mm256_add_pd(a7, _mm256_mul_pd(_mm256_loadu_pd(p0 + 7 + t), v));
  }
  edge_store(a0, e, o); edge_store(a1, e + 1, o + 1);
  edge_store(a2, e + 2, o + 2); edge_store(a3, e + 3, o + 3);
  edge_store(a4, e + 4, o + 4); edge_store(a5, e + 5, o + 5);
  edge_store(a6, e + 6, o + 6); edge_store(a7, e + 7, o + 7);
}

static void edge_group4(const double *p0, const double *q0, double *e, double *o)
{
  __m256d a0 = _mm256_setzero_pd(), a1 = a0, a2 = a0, a3 = a0;
  size_t t;
  for (t = 0; t < 256u; t += 4) {
    const __m256d v = _mm256_loadu_pd(q0 + t);
    a0 = _mm256_add_pd(a0, _mm256_mul_pd(_mm256_loadu_pd(p0 + t), v));
    a1 = _mm256_add_pd(a1, _mm256_mul_pd(_mm256_loadu_pd(p0 + 1 + t), v));
    a2 = _mm256_add_pd(a2, _mm256_mul_pd(_mm256_loadu_pd(p0 + 2 + t), v));
    a3 = _mm256_add_pd(a3, _mm256_mul_pd(_mm256_loadu_pd(p0 + 3 + t), v));
  }
  edge_store(a0, e, o); edge_store(a1, e + 1, o + 1);
  edge_store(a2, e + 2, o + 2); edge_store(a3, e + 3, o + 3);
}

static void edge_blocks(const double *y, size_t n, size_t k0, unsigned nlags,
                        size_t b, double *e, double *o)
{
  unsigned l = 0;
  /* y[i - k] of block b starts at 256 b for every lag */
  for (; l + 8 <= nlags && k0 + l + 7 + 256u * (b + 1) <= n; l += 8)
    edge_group8(y + k0 + l + 256u * b, y + 256u * b, e + l, o + l);
  for (; l + 4 <= nlags && k0 + l + 3 + 256u * (b + 1) <= n; l += 4)
    edge_group4(y + k0 + l + 256u * b, y + 256u * b, e + l, o + l);
  for (; l < nlags; ++l) {
    const size_t k = k0 + l, i = k + 256u * b;
    if (i >= n) { e[l] = o[l] = 0.0; continue; } /* no block b (lane masked) */
    edge_block1(y, i, n - i > 256u ? i + 256u : n, k, e + l, o + l);
  }
}

/* Double-double helpers on four lanes: the scalar dsd_edge.c functions,
 * operation for operation. */
static inline void v_two_sum(__m256d a, __m256d b, __m256d *hi, __m256d *lo)
{
  const __m256d s = _mm256_add_pd(a, b), v = _mm256_sub_pd(s, a);
  *lo = _mm256_add_pd(_mm256_sub_pd(a, _mm256_sub_pd(s, v)), _mm256_sub_pd(b, v));
  *hi = s;
}

static inline void v_quick_two_sum(__m256d a, __m256d b, __m256d *hi, __m256d *lo)
{
  const __m256d s = _mm256_add_pd(a, b);
  *lo = _mm256_sub_pd(b, _mm256_sub_pd(s, a));
  *hi = s;
}

static inline void v_dd_add(__m256d xh, __m256d xl, __m256d yh, __m256d yl,
                            __m256d *rh, __m256d *rl)
{
  __m256d sh, sl, th, tl;
  v_two_sum(xh, yh, &sh, &sl);
  v_two_sum(xl, yl, &th, &tl);
  sl = _mm256_add_pd(sl, th);
  v_quick_two_sum(sh, sl, &sh, &sl);
  sl = _mm256_add_pd(sl, tl);
  v_quick_two_sum(sh, sl, rh, rl);
}

static inline void v_split(__m256d a, __m256d *hi, __m256d *lo)
{
  const __m256d c = _mm256_mul_pd(_mm256_set1_pd(134217729.0), a);
  *hi = _mm256_sub_pd(c, _mm256_sub_pd(c, a));
  *lo = _mm256_sub_pd(a, *hi);
}

/* (xh, xl) * (yh, yl): two_prod, then p.lo += x.hi * y.lo + x.lo * y.hi. */
static inline void v_dd_mul(__m256d xh, __m256d xl, __m256d yh, __m256d yl,
                            __m256d *rh, __m256d *rl)
{
  __m256d ph, pl, ah, al, bh, bl;
  ph = _mm256_mul_pd(xh, yh);
  v_split(xh, &ah, &al);
  v_split(yh, &bh, &bl);
  pl = _mm256_add_pd(_mm256_add_pd(_mm256_add_pd(_mm256_sub_pd(_mm256_mul_pd(ah, bh), ph),
                                                 _mm256_mul_pd(ah, bl)),
                                   _mm256_mul_pd(al, bh)),
                     _mm256_mul_pd(al, bl));
  pl = _mm256_add_pd(pl, _mm256_add_pd(_mm256_mul_pd(xh, yl), _mm256_mul_pd(xl, yh)));
  v_quick_two_sum(ph, pl, rh, rl);
}

void lsx_dsd_edge_autocorr_avx2(const double *y, size_t n, unsigned m,
                                double *aut, double *autl)
{
  unsigned k0;
  for (k0 = 0; k0 <= m; k0 += 16) {
    const unsigned nl = m + 1 - k0 < 16 ? m + 1 - k0 : 16;
    const size_t nb = n > k0 ? (n - k0 + 255u) / 256u : 0;
    __m256d ah[4], al[4];
    double e[16], o[16], th[4], tl[4];
    size_t b;
    unsigned g, l;
    for (g = 0; g < 4; ++g) ah[g] = al[g] = _mm256_setzero_pd();
    for (l = 0; l < 16; ++l) e[l] = o[l] = 0.0; /* lanes beyond nl stay 0 */
    for (b = 0; b < nb; ++b) {
      /* lags with a block b: k0 + l + 256 b < n */
      const size_t have = n - 256u * b > k0 ? n - 256u * b - k0 : 0;
      edge_blocks(y, n, k0, nl, b, e, o);
      for (g = 0; 4 * g < nl; ++g) {
        __m256d sh, sl, rh, rl;
        v_two_sum(_mm256_loadu_pd(e + 4 * g), _mm256_loadu_pd(o + 4 * g), &sh, &sl);
        v_dd_add(ah[g], al[g], sh, sl, &rh, &rl);
        if (have >= 4 * g + 4) { ah[g] = rh; al[g] = rl; }
        else { /* keep the lanes of lags without block b */
          const __m256i lane = _mm256_setr_epi64x(4 * g, 4 * g + 1, 4 * g + 2, 4 * g + 3);
          const __m256d keep = _mm256_castsi256_pd(
              _mm256_cmpgt_epi64(_mm256_set1_epi64x((long long)have), lane));
          ah[g] = _mm256_blendv_pd(ah[g], rh, keep);
          al[g] = _mm256_blendv_pd(al[g], rl, keep);
        }
      }
    }
    for (g = 0; 4 * g < nl; ++g) {
      _mm256_storeu_pd(th, ah[g]);
      _mm256_storeu_pd(tl, al[g]);
      for (l = 0; l < 4 && 4 * g + l < nl; ++l) {
        aut[k0 + 4 * g + l] = th[l];
        autl[k0 + 4 * g + l] = tl[l];
      }
    }
  }
}

/* Reversed load: lanes x[i], x[i-1], x[i-2], x[i-3]. */
static inline __m256d load_rev(const double *x, size_t i)
{
  return _mm256_permute4x64_pd(_mm256_loadu_pd(x + i - 3), 0x1B);
}

unsigned lsx_dsd_edge_lev_dot_avx2(const double *ch, const double *cl,
                                   const double *ah, const double *al, unsigned i,
                                   double *qh, double *ql)
{
  /* lanes of (h0, l0): p[0..3]; (h1, l1): p[4..7] */
  __m256d h0 = _mm256_setzero_pd(), l0 = h0, h1 = h0, l1 = h0, rh, rl;
  unsigned j = 0;
  for (; j + 7 < i; j += 8) {
    v_dd_mul(_mm256_loadu_pd(ch + j), _mm256_loadu_pd(cl + j),
             load_rev(ah, i - j), load_rev(al, i - j), &rh, &rl);
    v_dd_add(h0, l0, rh, rl, &h0, &l0);
    v_dd_mul(_mm256_loadu_pd(ch + j + 4), _mm256_loadu_pd(cl + j + 4),
             load_rev(ah, i - j - 4), load_rev(al, i - j - 4), &rh, &rl);
    v_dd_add(h1, l1, rh, rl, &h1, &l1);
  }
  v_dd_add(h0, l0, h1, l1, &rh, &rl);
  _mm256_storeu_pd(qh, rh);
  _mm256_storeu_pd(ql, rl);
  return j;
}

unsigned lsx_dsd_edge_lev_update_avx2(double *ch, double *cl, unsigned i,
                                      double rh, double rl)
{
  const __m256d vh = _mm256_set1_pd(rh), vl = _mm256_set1_pd(rl);
  unsigned j = 0;
  for (; j + 4 <= i / 2; j += 4) {
    const size_t k = i - 1 - j; /* mirror lanes k, k-1, k-2, k-3 */
    const __m256d loh = _mm256_loadu_pd(ch + j), lol = _mm256_loadu_pd(cl + j);
    const __m256d hih = load_rev(ch, k), hil = load_rev(cl, k);
    __m256d mh, ml, nh, nl;
    v_dd_mul(vh, vl, hih, hil, &mh, &ml);
    v_dd_add(loh, lol, mh, ml, &nh, &nl);
    _mm256_storeu_pd(ch + j, nh);
    _mm256_storeu_pd(cl + j, nl);
    v_dd_mul(vh, vl, loh, lol, &mh, &ml);
    v_dd_add(hih, hil, mh, ml, &nh, &nl);
    _mm256_storeu_pd(ch + k - 3, _mm256_permute4x64_pd(nh, 0x1B));
    _mm256_storeu_pd(cl + k - 3, _mm256_permute4x64_pd(nl, 0x1B));
  }
  return j;
}

/* One extrapolated value from the state of its sixteen partial sums after
 * the groups before g0 (a_q lane l is s[4 q + l]): the groups g0 .. end,
 * then the combination and the remainder, as dot16() in dsd_edge.c. */
static inline double edge_dot_finish(const double *x, const double *r, unsigned m,
                                     unsigned g0, __m256d a0, __m256d a1,
                                     __m256d a2, __m256d a3)
{
  double t[4];
  unsigned k = 16u * g0;
  for (; k + 15 < m; k += 16) {
    a0 = _mm256_add_pd(a0, _mm256_mul_pd(_mm256_loadu_pd(x + k), _mm256_loadu_pd(r + k)));
    a1 = _mm256_add_pd(a1, _mm256_mul_pd(_mm256_loadu_pd(x + k + 4), _mm256_loadu_pd(r + k + 4)));
    a2 = _mm256_add_pd(a2, _mm256_mul_pd(_mm256_loadu_pd(x + k + 8), _mm256_loadu_pd(r + k + 8)));
    a3 = _mm256_add_pd(a3, _mm256_mul_pd(_mm256_loadu_pd(x + k + 12), _mm256_loadu_pd(r + k + 12)));
  }
  _mm256_storeu_pd(t, _mm256_add_pd(_mm256_add_pd(a0, a1), _mm256_add_pd(a2, a3)));
  for (; k < m; ++k) t[0] += x[k] * r[k];
  return -((t[0] + t[1]) + (t[2] + t[3]));
}

#define EDGE_ACCEPT(v, at) do { \
    const double v_ = (v); \
    if (!(v_ <= bound && v_ >= -bound)) return (at); \
    y[m + (at)] = v_; out[at] = v_; e += v_ * v_; \
  } while (0)

size_t lsx_dsd_edge_extrapolate_avx2(const double *r, unsigned m, double *y,
                                     double *out, size_t nout, double bound,
                                     double *energy)
{
  /* Three values at a time: in the groups of 16 that hold only known samples
   * for all three (16 g + 16 <= m - 2), each coefficient load serves the
   * three windows y + i, y + i + 1, y + i + 2. The later groups need the
   * values just computed and run per value, in order. Each value's partial
   * sums see the same products in the same order as a single dot product. */
  const unsigned gk = m >= 2 ? (m - 2) / 16 : 0;
  const __m256d z = _mm256_setzero_pd();
  double e = *energy;
  size_t i = 0;
  for (; i + 3 <= nout; i += 3) {
    const double *x0 = y + i, *x1 = x0 + 1, *x2 = x0 + 2;
    __m256d a00 = z, a01 = z, a02 = z, a03 = z, a10 = z, a11 = z, a12 = z, a13 = z;
    __m256d a20 = z, a21 = z, a22 = z, a23 = z, v;
    unsigned k;
    for (k = 0; k < 16u * gk; k += 16) {
      v = _mm256_loadu_pd(r + k);
      a00 = _mm256_add_pd(a00, _mm256_mul_pd(_mm256_loadu_pd(x0 + k), v));
      a10 = _mm256_add_pd(a10, _mm256_mul_pd(_mm256_loadu_pd(x1 + k), v));
      a20 = _mm256_add_pd(a20, _mm256_mul_pd(_mm256_loadu_pd(x2 + k), v));
      v = _mm256_loadu_pd(r + k + 4);
      a01 = _mm256_add_pd(a01, _mm256_mul_pd(_mm256_loadu_pd(x0 + k + 4), v));
      a11 = _mm256_add_pd(a11, _mm256_mul_pd(_mm256_loadu_pd(x1 + k + 4), v));
      a21 = _mm256_add_pd(a21, _mm256_mul_pd(_mm256_loadu_pd(x2 + k + 4), v));
      v = _mm256_loadu_pd(r + k + 8);
      a02 = _mm256_add_pd(a02, _mm256_mul_pd(_mm256_loadu_pd(x0 + k + 8), v));
      a12 = _mm256_add_pd(a12, _mm256_mul_pd(_mm256_loadu_pd(x1 + k + 8), v));
      a22 = _mm256_add_pd(a22, _mm256_mul_pd(_mm256_loadu_pd(x2 + k + 8), v));
      v = _mm256_loadu_pd(r + k + 12);
      a03 = _mm256_add_pd(a03, _mm256_mul_pd(_mm256_loadu_pd(x0 + k + 12), v));
      a13 = _mm256_add_pd(a13, _mm256_mul_pd(_mm256_loadu_pd(x1 + k + 12), v));
      a23 = _mm256_add_pd(a23, _mm256_mul_pd(_mm256_loadu_pd(x2 + k + 12), v));
    }
    EDGE_ACCEPT(edge_dot_finish(x0, r, m, gk, a00, a01, a02, a03), i);
    EDGE_ACCEPT(edge_dot_finish(x1, r, m, gk, a10, a11, a12, a13), i + 1);
    EDGE_ACCEPT(edge_dot_finish(x2, r, m, gk, a20, a21, a22, a23), i + 2);
  }
  for (; i < nout; ++i) EDGE_ACCEPT(edge_dot_finish(y + i, r, m, 0, z, z, z, z), i);
  *energy = e;
  return nout;
}
#undef EDGE_ACCEPT

const lsx_dsd_kernel lsx_dsd_kernel_avx2 = {
  "avx2", LSX_DSD_CPU_SSE2|LSX_DSD_CPU_AVX1|LSX_DSD_CPU_AVX2,
  fir_avx2_block,lsx_dsd_fir_avx2_direct,sdm_avx2_block
};

#if defined(__GNUC__) && !defined(__clang__)
# pragma GCC pop_options
#endif
