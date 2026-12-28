/* Edge prediction kernels for aarch64 Advanced SIMD (NEON), used by
 * dsd_edge.c. They have the contracts of the AVX2 edge kernels
 * (dsd_kernels.h) with two lanes per vector: each lane is one of the scalar
 * code's independent sums or elements, computed with the same operations in
 * the same order and a separate multiply and add (no FMA), so the results
 * are bit-identical to the scalar code. Advanced SIMD is part of the aarch64
 * base architecture, so no run-time CPU check is needed. */
#if defined(__clang__)
# pragma clang fp contract(off)
#elif defined(__GNUC__)
# pragma GCC optimize ("fp-contract=off")
#endif

#include "soxconfig.h"
#include "dsd_kernels.h"

#if defined(__FAST_MATH__)
#error "the edge continuation requires strict IEEE-754 arithmetic"
#endif

#if defined(HAVE_DSD_EDGE_NEON)
#include <arm_neon.h>
#include <stddef.h>

/* ---- autocorrelation: one block of 256 products per lag ---- */

/* The lane sums of one lag's block: e = s0 + s1, o = s2 + s3, where a01
 * holds (s0, s1) and a23 holds (s2, s3). */
static inline void edge_store(float64x2_t a01, float64x2_t a23, double *e, double *o)
{
  *e = vgetq_lane_f64(a01, 0) + vgetq_lane_f64(a01, 1);
  *o = vgetq_lane_f64(a23, 0) + vgetq_lane_f64(a23, 1);
}

/* One block of the generic shape: [i, end) of lag k, lanes as the scalar code. */
static void edge_block1(const double *y, size_t i, size_t end, size_t k,
                        double *e, double *o)
{
  float64x2_t a01 = vdupq_n_f64(0.0), a23 = a01;
  double s[4];
  for (; i + 3 < end; i += 4) {
    a01 = vaddq_f64(a01, vmulq_f64(vld1q_f64(y + i), vld1q_f64(y + i - k)));
    a23 = vaddq_f64(a23, vmulq_f64(vld1q_f64(y + i + 2), vld1q_f64(y + i + 2 - k)));
  }
  vst1q_f64(s, a01);
  vst1q_f64(s + 2, a23);
  for (; i < end; ++i) s[0] += y[i] * y[i - k];
  *e = s[0] + s[1];
  *o = s[2] + s[3];
}

/* Full block b of the lags k0 + l .. k0 + l + 7: the block data y[256 b ..]
 * (q0) is loaded once for all eight lags, and the sixteen accumulators are
 * independent chains. Each lag's own arithmetic is that of edge_block1. */
static void edge_group8(const double *p0, const double *q0, double *e, double *o)
{
  float64x2_t a[16];
  size_t t;
  unsigned l;
  for (l = 0; l < 16; ++l) a[l] = vdupq_n_f64(0.0);
  for (t = 0; t < 256u; t += 4) {
    const float64x2_t v01 = vld1q_f64(q0 + t), v23 = vld1q_f64(q0 + t + 2);
    for (l = 0; l < 8; ++l) {
      a[2 * l] = vaddq_f64(a[2 * l], vmulq_f64(vld1q_f64(p0 + l + t), v01));
      a[2 * l + 1] = vaddq_f64(a[2 * l + 1], vmulq_f64(vld1q_f64(p0 + l + t + 2), v23));
    }
  }
  for (l = 0; l < 8; ++l) edge_store(a[2 * l], a[2 * l + 1], e + l, o + l);
}

static void edge_group4(const double *p0, const double *q0, double *e, double *o)
{
  float64x2_t a[8];
  size_t t;
  unsigned l;
  for (l = 0; l < 8; ++l) a[l] = vdupq_n_f64(0.0);
  for (t = 0; t < 256u; t += 4) {
    const float64x2_t v01 = vld1q_f64(q0 + t), v23 = vld1q_f64(q0 + t + 2);
    for (l = 0; l < 4; ++l) {
      a[2 * l] = vaddq_f64(a[2 * l], vmulq_f64(vld1q_f64(p0 + l + t), v01));
      a[2 * l + 1] = vaddq_f64(a[2 * l + 1], vmulq_f64(vld1q_f64(p0 + l + t + 2), v23));
    }
  }
  for (l = 0; l < 4; ++l) edge_store(a[2 * l], a[2 * l + 1], e + l, o + l);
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

/* ---- double-double on two lanes: dsd_edge.c's functions, operation for
 * operation ---- */

static inline void v_two_sum(float64x2_t a, float64x2_t b, float64x2_t *hi, float64x2_t *lo)
{
  const float64x2_t s = vaddq_f64(a, b), v = vsubq_f64(s, a);
  *lo = vaddq_f64(vsubq_f64(a, vsubq_f64(s, v)), vsubq_f64(b, v));
  *hi = s;
}

static inline void v_quick_two_sum(float64x2_t a, float64x2_t b, float64x2_t *hi,
                                   float64x2_t *lo)
{
  const float64x2_t s = vaddq_f64(a, b);
  *lo = vsubq_f64(b, vsubq_f64(s, a));
  *hi = s;
}

static inline void v_dd_add(float64x2_t xh, float64x2_t xl, float64x2_t yh, float64x2_t yl,
                            float64x2_t *rh, float64x2_t *rl)
{
  float64x2_t sh, sl, th, tl;
  v_two_sum(xh, yh, &sh, &sl);
  v_two_sum(xl, yl, &th, &tl);
  sl = vaddq_f64(sl, th);
  v_quick_two_sum(sh, sl, &sh, &sl);
  sl = vaddq_f64(sl, tl);
  v_quick_two_sum(sh, sl, rh, rl);
}

static inline void v_split(float64x2_t a, float64x2_t *hi, float64x2_t *lo)
{
  const float64x2_t c = vmulq_f64(vdupq_n_f64(134217729.0), a);
  *hi = vsubq_f64(c, vsubq_f64(c, a));
  *lo = vsubq_f64(a, *hi);
}

/* (xh, xl) * (yh, yl): two_prod, then p.lo += x.hi * y.lo + x.lo * y.hi. */
static inline void v_dd_mul(float64x2_t xh, float64x2_t xl, float64x2_t yh, float64x2_t yl,
                            float64x2_t *rh, float64x2_t *rl)
{
  float64x2_t ph, pl, ah, al, bh, bl;
  ph = vmulq_f64(xh, yh);
  v_split(xh, &ah, &al);
  v_split(yh, &bh, &bl);
  pl = vaddq_f64(vaddq_f64(vaddq_f64(vsubq_f64(vmulq_f64(ah, bh), ph), vmulq_f64(ah, bl)),
                           vmulq_f64(al, bh)),
                 vmulq_f64(al, bl));
  pl = vaddq_f64(pl, vaddq_f64(vmulq_f64(xh, yl), vmulq_f64(xl, yh)));
  v_quick_two_sum(ph, pl, rh, rl);
}

void lsx_dsd_edge_autocorr_neon(const double *y, size_t n, unsigned m,
                                double *aut, double *autl)
{
  unsigned k0;
  for (k0 = 0; k0 <= m; k0 += 16) {
    const unsigned nl = m + 1 - k0 < 16 ? m + 1 - k0 : 16;
    const size_t nb = n > k0 ? (n - k0 + 255u) / 256u : 0;
    float64x2_t ah[8], al[8];
    double e[16], o[16];
    size_t b;
    unsigned g, l;
    for (g = 0; g < 8; ++g) ah[g] = al[g] = vdupq_n_f64(0.0);
    for (l = 0; l < 16; ++l) e[l] = o[l] = 0.0; /* lanes beyond nl stay 0 */
    for (b = 0; b < nb; ++b) {
      /* lags with a block b: k0 + l + 256 b < n */
      const size_t have = n - 256u * b > k0 ? n - 256u * b - k0 : 0;
      edge_blocks(y, n, k0, nl, b, e, o);
      for (g = 0; 2 * g < nl; ++g) {
        float64x2_t sh, sl, rh, rl;
        v_two_sum(vld1q_f64(e + 2 * g), vld1q_f64(o + 2 * g), &sh, &sl);
        v_dd_add(ah[g], al[g], sh, sl, &rh, &rl);
        if (have >= 2 * g + 2) { ah[g] = rh; al[g] = rl; }
        else if (have > 2 * g) { /* only the first lane's lag has block b */
          ah[g] = vsetq_lane_f64(vgetq_lane_f64(rh, 0), ah[g], 0);
          al[g] = vsetq_lane_f64(vgetq_lane_f64(rl, 0), al[g], 0);
        }
      }
    }
    for (g = 0; 2 * g < nl; ++g) {
      aut[k0 + 2 * g] = vgetq_lane_f64(ah[g], 0);
      autl[k0 + 2 * g] = vgetq_lane_f64(al[g], 0);
      if (2 * g + 1 < nl) {
        aut[k0 + 2 * g + 1] = vgetq_lane_f64(ah[g], 1);
        autl[k0 + 2 * g + 1] = vgetq_lane_f64(al[g], 1);
      }
    }
  }
}

/* ---- Levinson recursion ---- */

/* Reversed load: lanes x[i], x[i - 1]. */
static inline float64x2_t load_rev(const double *x, size_t i)
{
  const float64x2_t v = vld1q_f64(x + i - 1);
  return vextq_f64(v, v, 1);
}

unsigned lsx_dsd_edge_lev_dot_neon(const double *ch, const double *cl,
                                   const double *ah, const double *al, unsigned i,
                                   double *qh, double *ql)
{
  /* lanes of (h[g], l[g]): p[2 g], p[2 g + 1] */
  float64x2_t h[4], l[4], rh, rl;
  unsigned j = 0, g;
  for (g = 0; g < 4; ++g) h[g] = l[g] = vdupq_n_f64(0.0);
  for (; j + 7 < i; j += 8)
    for (g = 0; g < 4; ++g) {
      v_dd_mul(vld1q_f64(ch + j + 2 * g), vld1q_f64(cl + j + 2 * g),
               load_rev(ah, i - j - 2 * g), load_rev(al, i - j - 2 * g), &rh, &rl);
      v_dd_add(h[g], l[g], rh, rl, &h[g], &l[g]);
    }
  /* q[l] = p[l] + p[l + 4] */
  v_dd_add(h[0], l[0], h[2], l[2], &rh, &rl);
  vst1q_f64(qh, rh);
  vst1q_f64(ql, rl);
  v_dd_add(h[1], l[1], h[3], l[3], &rh, &rl);
  vst1q_f64(qh + 2, rh);
  vst1q_f64(ql + 2, rl);
  return j;
}

unsigned lsx_dsd_edge_lev_update_neon(double *ch, double *cl, unsigned i,
                                      double rh, double rl)
{
  const float64x2_t vh = vdupq_n_f64(rh), vl = vdupq_n_f64(rl);
  unsigned j = 0;
  for (; j + 2 <= i / 2; j += 2) {
    const size_t k = i - 1 - j; /* mirror lanes k, k - 1 */
    const float64x2_t loh = vld1q_f64(ch + j), lol = vld1q_f64(cl + j);
    const float64x2_t hih = load_rev(ch, k), hil = load_rev(cl, k);
    float64x2_t mh, ml, nh, nl;
    v_dd_mul(vh, vl, hih, hil, &mh, &ml);
    v_dd_add(loh, lol, mh, ml, &nh, &nl);
    vst1q_f64(ch + j, nh);
    vst1q_f64(cl + j, nl);
    v_dd_mul(vh, vl, loh, lol, &mh, &ml);
    v_dd_add(hih, hil, mh, ml, &nh, &nl);
    vst1q_f64(ch + k - 1, vextq_f64(nh, nh, 1));
    vst1q_f64(cl + k - 1, vextq_f64(nl, nl, 1));
  }
  return j;
}

/* ---- extrapolation ---- */

/* One extrapolated value from the state of its sixteen partial sums after
 * the groups before g0 (a[q] lanes are s[2 q], s[2 q + 1]): the groups
 * g0 .. end, then the combination and the remainder, as dot16() in
 * dsd_edge.c: t[l] = (s[l] + s[l + 4]) + (s[l + 8] + s[l + 12]). */
static inline double edge_dot_finish(const double *x, const double *r, unsigned m,
                                     unsigned g0, float64x2_t *a)
{
  double t[4];
  unsigned k = 16u * g0, q;
  for (; k + 15 < m; k += 16)
    for (q = 0; q < 8; ++q)
      a[q] = vaddq_f64(a[q], vmulq_f64(vld1q_f64(x + k + 2 * q), vld1q_f64(r + k + 2 * q)));
  vst1q_f64(t, vaddq_f64(vaddq_f64(a[0], a[2]), vaddq_f64(a[4], a[6])));
  vst1q_f64(t + 2, vaddq_f64(vaddq_f64(a[1], a[3]), vaddq_f64(a[5], a[7])));
  for (; k < m; ++k) t[0] += x[k] * r[k];
  return -((t[0] + t[1]) + (t[2] + t[3]));
}

#define EDGE_ACCEPT(v, at) do { \
    const double v_ = (v); \
    if (!(v_ <= bound && v_ >= -bound)) return (at); \
    y[m + (at)] = v_; out[at] = v_; e += v_ * v_; \
  } while (0)

size_t lsx_dsd_edge_extrapolate_neon(const double *r, unsigned m, double *y,
                                     double *out, size_t nout, double bound,
                                     double *energy)
{
  /* Three values at a time, as the AVX2 kernel: in the groups of 16 that
   * hold only known samples for all three windows (16 g + 16 <= m - 2), each
   * coefficient load serves y + i, y + i + 1 and y + i + 2. The later groups
   * need the values just computed and run per value, in order. */
  const unsigned gk = m >= 2 ? (m - 2) / 16 : 0;
  double e = *energy;
  size_t i = 0;
  unsigned q;
  for (; i + 3 <= nout; i += 3) {
    const double *x0 = y + i, *x1 = x0 + 1, *x2 = x0 + 2;
    float64x2_t a0[8], a1[8], a2[8];
    unsigned k;
    for (q = 0; q < 8; ++q) a0[q] = a1[q] = a2[q] = vdupq_n_f64(0.0);
    for (k = 0; k < 16u * gk; k += 16)
      for (q = 0; q < 8; ++q) {
        const float64x2_t v = vld1q_f64(r + k + 2 * q);
        a0[q] = vaddq_f64(a0[q], vmulq_f64(vld1q_f64(x0 + k + 2 * q), v));
        a1[q] = vaddq_f64(a1[q], vmulq_f64(vld1q_f64(x1 + k + 2 * q), v));
        a2[q] = vaddq_f64(a2[q], vmulq_f64(vld1q_f64(x2 + k + 2 * q), v));
      }
    EDGE_ACCEPT(edge_dot_finish(x0, r, m, gk, a0), i);
    EDGE_ACCEPT(edge_dot_finish(x1, r, m, gk, a1), i + 1);
    EDGE_ACCEPT(edge_dot_finish(x2, r, m, gk, a2), i + 2);
  }
  for (; i < nout; ++i) {
    float64x2_t a[8];
    for (q = 0; q < 8; ++q) a[q] = vdupq_n_f64(0.0);
    EDGE_ACCEPT(edge_dot_finish(y + i, r, m, 0, a), i);
  }
  *energy = e;
  return nout;
}
#undef EDGE_ACCEPT

#else
/* Not an aarch64 build: this translation unit has no code. */
typedef int lsx_dsd_edge_neon_unused;
#endif
