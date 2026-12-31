/* Finite-stream edge continuation (see dsd_edge.h). Compiled with the strict
 * binary64 flags: no contraction, no reassociation (the double-double
 * helpers depend on that). All summation orders are fixed in the source, so
 * results do not depend on the compiler or the CPU. The recursion follows the
 * Vorbis/sox_ng form used by rate.c (Levinson-Durbin; lag window and damping
 * only for order <= 64), carried out in double-double. */
#include "soxconfig.h"
#include "dsd_edge.h"
#include "dsd_kernels.h"
#ifdef LSX_DSD_EDGE_LANES /* the build has dsd_edge_lanes.c */
#include "dsd_edge_lanes.h"
#endif
#include <float.h>
#include <stdlib.h>
#include <string.h>

/* Build-specific implementation of the existing AVX2 edge contracts. */
#if defined(HAVE_DSD_AVX2)
#define EDGE_VECTOR 1
#define edge_autocorr_v lsx_dsd_edge_autocorr_avx2
#define edge_lev_dot_v lsx_dsd_edge_lev_dot_avx2
#define edge_lev_update_v lsx_dsd_edge_lev_update_avx2
#define edge_extrapolate_v lsx_dsd_edge_extrapolate_avx2
#elif defined(HAVE_DSD_EDGE_NEON)
#define EDGE_VECTOR 1
#define edge_autocorr_v lsx_dsd_edge_autocorr_neon
#define edge_lev_dot_v lsx_dsd_edge_lev_dot_neon
#define edge_lev_update_v lsx_dsd_edge_lev_update_neon
#define edge_extrapolate_v lsx_dsd_edge_extrapolate_neon
#endif

/* The autocorrelation, the two O(m^2) loops of the Levinson recursion and
 * the extrapolation run in the isolated AVX2 tier when it is built and the
 * host supports it, and the extrapolation in the AVX-512F tier when that is
 * available too; the kernels give bit-identical results (dsd_kernels.h).
 * SOX_DSD_KERNEL_FIR caps the level: unset, "auto" or "avx512" allow all,
 * "avx2" stops at AVX2, any other value selects the scalar code. Returns 0
 * (scalar), 1 (AVX2) or 2 (AVX2 and AVX-512F). */
static int simd_level(void)
{
#if defined(HAVE_DSD_AVX2) && defined(__x86_64__) && FLT_EVAL_METHOD == 0
  const unsigned need = LSX_DSD_CPU_SSE2 | LSX_DSD_CPU_AVX1 | LSX_DSD_CPU_AVX2;
  const char *forced = getenv("SOX_DSD_KERNEL_FIR");
  const unsigned host = lsx_dsd_features_host();
  int cap = 2;
  if (forced && *forced && strcmp(forced, "auto") && strcmp(forced, "avx512"))
    cap = strcmp(forced, "avx2") ? 0 : 1;
  if (!cap || (host & need) != need) return 0;
#if defined(HAVE_DSD_AVX512)
  if (cap == 2 && (host & (LSX_DSD_CPU_AVX512F | LSX_DSD_CPU_AVX512VL)) ==
      (LSX_DSD_CPU_AVX512F | LSX_DSD_CPU_AVX512VL))
    return 2; /* the AVX-512 tier needs VL too (dsd_kernels.h) */
#endif
  return 1;
#elif defined(HAVE_DSD_EDGE_NEON)
  const char *forced = getenv("SOX_DSD_KERNEL_FIR");
  if (!forced) forced = getenv("LSX_DSD_FIR_KERNEL");
  return !forced || !*forced || !strcmp(forced, "auto") ||
      !strcmp(forced, "avx2") || !strcmp(forced, "avx512") ||
      !strcmp(forced, "lut");
#else
  return 0;
#endif
}

/* ---- double-double arithmetic (Dekker / Knuth; exact without FMA) ---- */
typedef struct { double hi, lo; } dd;

static dd two_sum(double a, double b)
{
  dd r;
  double v;
  r.hi = a + b;
  v = r.hi - a;
  r.lo = (a - (r.hi - v)) + (b - v);
  return r;
}

static dd quick_two_sum(double a, double b) /* |a| >= |b| or a == 0 */
{
  dd r;
  r.hi = a + b;
  r.lo = b - (r.hi - a);
  return r;
}

static void split(double a, double *hi, double *lo)
{
  const double c = 134217729.0 * a; /* 2^27 + 1 */
  *hi = c - (c - a);
  *lo = a - *hi;
}

static dd two_prod(double a, double b)
{
  dd r;
  double ah, al, bh, bl;
  r.hi = a * b;
  split(a, &ah, &al);
  split(b, &bh, &bl);
  r.lo = ((ah * bh - r.hi) + ah * bl + al * bh) + al * bl;
  return r;
}

static dd dd_add(dd x, dd y)
{
  dd s = two_sum(x.hi, y.hi), t = two_sum(x.lo, y.lo);
  s.lo += t.hi;
  s = quick_two_sum(s.hi, s.lo);
  s.lo += t.lo;
  return quick_two_sum(s.hi, s.lo);
}

static dd dd_neg(dd x)
{
  x.hi = -x.hi;
  x.lo = -x.lo;
  return x;
}

static dd dd_mul(dd x, dd y)
{
  dd p = two_prod(x.hi, y.hi);
  p.lo += x.hi * y.lo + x.lo * y.hi;
  return quick_two_sum(p.hi, p.lo);
}

static dd dd_mul_d(dd x, double b)
{
  dd p = two_prod(x.hi, b);
  p.lo += x.lo * b;
  return quick_two_sum(p.hi, p.lo);
}

static dd dd_div(dd x, dd y)
{
  const double q1 = x.hi / y.hi;
  double q2, q3;
  dd r = dd_add(x, dd_neg(dd_mul_d(y, q1)));
  q2 = r.hi / y.hi;
  r = dd_add(r, dd_neg(dd_mul_d(y, q2)));
  q3 = r.hi / y.hi;
  r = quick_two_sum(q1, q2);
  return dd_add(r, two_sum(q3, 0.0));
}

/* (4t(1-t))^2 at the sample centre t = (i + 0.5) / n: a smooth taper close
 * to the Hann window, from arithmetic only. */
static double taper(size_t i, size_t n)
{
  const double t = ((double)i + 0.5) / (double)n;
  const double u = 4.0 * t * (1.0 - t);
  return u * u;
}

/* aut[k] = sum_{i>=k} y[i] y[i-k] as double-double (hi in aut, lo in autl).
 * Each block of 256 products is summed in four interleaved partial sums
 * combined in a fixed order; the block sums are accumulated exactly enough
 * (double-double) that the total error stays near the block level. */
#define LSX_DSD_EDGE_BLOCK 256u
#ifdef LSX_DSD_EDGE_LANES
#define EDGE_LAGS 64u /* per task */
typedef struct { const double *y; size_t n; unsigned m; double *aut, *autl; } autocorr_job;
static void autocorr_task(void *opaque, unsigned index)
{
  const autocorr_job *a = opaque;
  const unsigned from = index * EDGE_LAGS, to = from + EDGE_LAGS - 1;
  lsx_dsd_edge_lanes_autocorr(a->y, a->n, from, to < a->m ? to : a->m, a->aut, a->autl);
}
static void help_task(void *opaque, unsigned index)
{
  (void)index;
  lsx_dsd_edge_lanes_help(opaque);
}
#endif

static void autocorr(const double *y, size_t n, unsigned m, double *aut, double *autl,
                     int simd, lsx_dsd_edge_help *help)
{
  unsigned k;
#ifdef LSX_DSD_EDGE_LANES
  if (simd == 2) {
    autocorr_job a;
    a.y = y; a.n = n; a.m = m; a.aut = aut; a.autl = autl;
    if (help && help->threads > 1 && m >= 2 * EDGE_LAGS) {
      help->begin(help, autocorr_task, &a, m / EDGE_LAGS + 1);
      help->end(help);
    } else lsx_dsd_edge_lanes_autocorr(y, n, 0, m, aut, autl);
    return;
  }
#endif
  (void)help;
  for (k = 0; k <= m; ++k) {
    dd acc = {0.0, 0.0};
    size_t i = k;
#if defined(EDGE_VECTOR)
    if (simd) break; /* the lag-grouped AVX2 loop below */
#else
    (void)simd;
#endif
    while (i < n) {
      const size_t end = n - i > LSX_DSD_EDGE_BLOCK ? i + LSX_DSD_EDGE_BLOCK : n;
      double s0 = 0, s1 = 0, s2 = 0, s3 = 0;
      for (; i + 3 < end; i += 4) {
        s0 += y[i] * y[i - k];
        s1 += y[i + 1] * y[i + 1 - k];
        s2 += y[i + 2] * y[i + 2 - k];
        s3 += y[i + 3] * y[i + 3 - k];
      }
      for (; i < end; ++i) s0 += y[i] * y[i - k];
      acc = dd_add(acc, two_sum(s0 + s1, s2 + s3));
    }
    aut[k] = acc.hi;
    autl[k] = acc.lo;
  }
#if defined(EDGE_VECTOR)
  /* Same block sums and the same per-lag accumulation order (b ascending),
   * computed for 16 lags per pass (8 or 4 in parallel) so that the data is
   * reused from cache. */
  if (simd) edge_autocorr_v(y, n, m, aut, autl);
#endif
}

/* sum_{j<i} c[j] a[i-j] as double-double, in eight interleaved partial sums
 * p[j mod 8] over whole groups of 8; then q[l] = p[l] + p[l + 4], the
 * remaining terms added to q[0] in order, and (q0 + q1) + (q2 + q3). The
 * eight independent chains keep the sum from being bound by the latency of
 * one double-double addition. The AVX2 kernel (dsd_kernels.h) computes the
 * groups with the same operations in the same order. */
static dd lev_dot(const double *ch, const double *cl, const double *ah,
                  const double *al, unsigned i, int simd)
{
  dd q[4];
  unsigned j = 0, l;
#if defined(EDGE_VECTOR)
  if (simd) {
    double qh[4], ql[4];
    j = edge_lev_dot_v(ch, cl, ah, al, i, qh, ql);
    for (l = 0; l < 4; ++l) { q[l].hi = qh[l]; q[l].lo = ql[l]; }
  } else
#else
  (void)simd;
#endif
  {
    dd p[8];
    for (l = 0; l < 8; ++l) p[l].hi = p[l].lo = 0.0;
    for (; j + 7 < i; j += 8)
      for (l = 0; l < 8; ++l) {
        const dd c = {ch[j + l], cl[j + l]}, a = {ah[i - j - l], al[i - j - l]};
        p[l] = dd_add(p[l], dd_mul(c, a));
      }
    for (l = 0; l < 4; ++l) q[l] = dd_add(p[l], p[l + 4]);
  }
  for (; j < i; ++j) {
    const dd c = {ch[j], cl[j]}, a = {ah[i - j], al[i - j]};
    q[0] = dd_add(q[0], dd_mul(c, a));
  }
  return dd_add(dd_add(q[0], q[1]), dd_add(q[2], q[3]));
}

/* Levinson-Durbin in double-double with a white floor of ridge * aut[0].
 * Stops (keeping the lower, stable order) if a reflection coefficient is not
 * strictly inside (-1, 1) or the error vanishes. The double-double arrays a
 * and c are kept as separate high and low parts (ah, al: m + 1 doubles each;
 * ch, cl: m each; scratch). lpc receives the high parts of c in reverse
 * order, lpc[m - 1 - j] = c[j], so that lpc[k] multiplies the k-th sample of
 * the oldest-first window in extrapolate(). */
static void levinson(const double *aut, const double *autl, double *ah, double *al,
                     double *ch, double *cl, double *lpc, unsigned m, double ridge,
                     int simd)
{
  dd error, a0;
  double epsilon;
  unsigned i, j;
  for (i = 0; i <= m; ++i) { ah[i] = aut[i]; al[i] = autl[i]; }
  for (j = 0; j < m; ++j) ch[j] = cl[j] = 0.0;
  if (m <= 64)
    for (i = 1; i <= m; ++i) {
      dd a = {ah[i], al[i]};
      a = dd_add(a, dd_neg(dd_mul_d(a, (0.008 * 0.008) * i * i)));
      ah[i] = a.hi; al[i] = a.lo;
    }
  a0.hi = ah[0]; a0.lo = al[0];
  error = dd_add(a0, dd_mul_d(a0, ridge));
  epsilon = 1e-30 * a0.hi;
#ifdef LSX_DSD_EDGE_LANES
  if (simd == 2) {
    /* The update of c and the next step's sum over it, in one pass. */
    double qh[4] = {0, 0, 0, 0}, ql[4] = {0, 0, 0, 0};
    unsigned summed = 0;
    for (i = 0; i < m; ++i) {
      const dd next = {ah[i + 1], al[i + 1]};
      dd q[4], r;
      if (!(error.hi > epsilon)) break;
      for (j = 0; j < 4; ++j) { q[j].hi = qh[j]; q[j].lo = ql[j]; }
      for (j = summed; j < i; ++j) {
        const dd c = {ch[j], cl[j]}, a = {ah[i - j], al[i - j]};
        q[0] = dd_add(q[0], dd_mul(c, a));
      }
      r = dd_neg(dd_add(next, dd_add(dd_add(q[0], q[1]), dd_add(q[2], q[3]))));
      r = dd_div(r, error);
      if (!(r.hi < 1.0 && r.hi > -1.0)) break;
      summed = lsx_dsd_edge_lanes_step(ch, cl, ah, al, i, r.hi, r.lo, qh, ql);
      error = dd_mul(error, dd_add(two_sum(1.0, 0.0), dd_neg(dd_mul(r, r))));
    }
  } else
#endif
  for (i = 0; i < m; ++i) {
    dd r;
    if (!(error.hi > epsilon)) break;
    {
      const dd next = {ah[i + 1], al[i + 1]};
      r = dd_neg(dd_add(next, lev_dot(ch, cl, ah, al, i, simd)));
    }
    r = dd_div(r, error);
    if (!(r.hi < 1.0 && r.hi > -1.0)) break;
    ch[i] = r.hi; cl[i] = r.lo;
    /* c[j] += r c[i-1-j] and c[i-1-j] += r c[j] (old values), j < i / 2:
     * independent per j, so the AVX2 kernel gives the same values. */
    j = 0;
#if defined(EDGE_VECTOR)
    if (simd) j = edge_lev_update_v(ch, cl, i, r.hi, r.lo);
#endif
    for (; j < i / 2; ++j) {
      const dd lo = {ch[j], cl[j]}, hi = {ch[i - 1 - j], cl[i - 1 - j]};
      const dd nlo = dd_add(lo, dd_mul(r, hi)), nhi = dd_add(hi, dd_mul(r, lo));
      ch[j] = nlo.hi; cl[j] = nlo.lo;
      ch[i - 1 - j] = nhi.hi; cl[i - 1 - j] = nhi.lo;
    }
    if (i & 1) {
      dd c = {ch[j], cl[j]};
      c = dd_add(c, dd_mul(c, r));
      ch[j] = c.hi; cl[j] = c.lo;
    }
    error = dd_mul(error, dd_add(two_sum(1.0, 0.0), dd_neg(dd_mul(r, r))));
  }
  if (m <= 64) {
    double damp = .999;
    for (j = 0; j < m; ++j) {
      dd c = {ch[j], cl[j]};
      c = dd_mul_d(c, damp);
      ch[j] = c.hi; cl[j] = c.lo;
      damp *= .999;
    }
  }
  for (j = 0; j < m; ++j) lpc[m - 1 - j] = ch[j];
}

/* y[0..m) holds the seed, most recent last (the sample next to the edge).
 * Writes out[i] = y[m + i] and validates every value. Rounding here enters
 * the recursion like a tiny innovation and is shaped by the model, so double
 * arithmetic is sufficient. Each value is the dot product of the window
 * y[i .. i + m) with the reversed coefficients, in sixteen interleaved
 * partial sums (k mod 16) and a fixed combination order: deterministic, and
 * not bound by add latency (the AVX2 kernel in dsd_kernels.h gives
 * the same bytes). */
static double dot16(const double *x, const double *r, unsigned m)
{
  double s[16], t[4];
  unsigned k = 0, l;
  for (l = 0; l < 16; ++l) s[l] = 0.0;
  for (; k + 15 < m; k += 16)
    for (l = 0; l < 16; ++l) s[l] += x[k + l] * r[k + l];
  for (l = 0; l < 4; ++l) t[l] = (s[l] + s[l + 4]) + (s[l + 8] + s[l + 12]);
  for (; k < m; ++k) t[0] += x[k] * r[k];
  return -((t[0] + t[1]) + (t[2] + t[3]));
}

static int extrapolate(const double *lpc, unsigned m, double *y, double *out,
                       size_t nout, double hist_ms, double bound, int simd,
                       lsx_dsd_edge_help *help)
{
  double energy = 0;
  size_t i;
#if defined(EDGE_VECTOR)
  /* The same values, three (AVX2) or twelve (AVX-512F) at a time where the
   * history allows (the kernels share the coefficient loads between the
   * windows). */
  if (simd) {
    size_t done;
#ifdef LSX_DSD_EDGE_LANES
    if (simd == 2 && help && help->threads > 1 && m >= 512 && nout >= 4096) {
      double room[LSX_DSD_EDGE_CHUNKS * LSX_DSD_EDGE_CHUNK * 16 + 8];
      lsx_dsd_edge_share s;
      memset(&s, 0, sizeof(s));
      s.r = lpc; s.m = m;
      s.state = (double *)(((uintptr_t)room + 63) & ~(uintptr_t)63);
      s.ticket = 255; /* no block yet */
      help->begin(help, help_task, &s,
          (help->threads < LSX_DSD_EDGE_CHUNKS ? help->threads : LSX_DSD_EDGE_CHUNKS) - 1);
      done = lsx_dsd_edge_lanes_extrapolate(&s, y, out, nout, bound, &energy);
      help->end(help);
    } else
#endif
#if defined(HAVE_DSD_AVX512)
    if (simd == 2) done = lsx_dsd_edge_extrapolate_avx512(lpc, m, y, out, nout, bound, &energy);
    else
#endif
    done = edge_extrapolate_v(lpc, m, y, out, nout, bound, &energy);
    if (done < nout) return 0;
    return !nout || energy <= LSX_DSD_EDGE_ENERGY * hist_ms * (double)nout;
  }
#else
  (void)simd;
#endif
  (void)help;
  for (i = 0; i < nout; ++i) {
    const double sum = dot16(y + i, lpc, m);
    if (!(sum <= bound && sum >= -bound)) return 0;
    y[m + i] = sum;
    out[i] = sum;
    energy += sum * sum;
  }
  return !nout || energy <= LSX_DSD_EDGE_ENERGY * hist_ms * (double)nout;
}

static unsigned order_for(size_t n, unsigned cap)
{
  const size_t m = (n - 1) / 2;
  return (unsigned)(m < cap ? m : cap);
}

/* Common tail: tapered history in y = work[0..n), seed[0..m). */
static int predict(size_t n, unsigned m, const double *seed, double *out,
                   size_t nout, double *work, double hist_ms, double bound,
                   const double *ridges, size_t nridges, lsx_dsd_edge_help *help)
{
  double *y = work, *aut = y + n, *autl = aut + LSX_DSD_EDGE_ORDER + 1;
  double *ah = autl + LSX_DSD_EDGE_ORDER + 1, *al = ah + LSX_DSD_EDGE_ORDER + 1;
  double *ch = al + LSX_DSD_EDGE_ORDER + 1, *cl = ch + LSX_DSD_EDGE_ORDER;
  double *lpc = cl + LSX_DSD_EDGE_ORDER, *ext = lpc + LSX_DSD_EDGE_ORDER;
  size_t r;
  const int simd = simd_level();
  autocorr(y, n, m, aut, autl, simd, help);
  if (!(aut[0] > 0)) return 0; /* digital silence: numeric zero is exact */
  for (r = 0; r < nridges; ++r) {
    levinson(aut, autl, ah, al, ch, cl, lpc, m, ridges[r], simd);
    memcpy(ext, seed, m * sizeof(*ext));
    if (extrapolate(lpc, m, ext, out, nout, hist_ms, bound, simd, help)) return 1;
  }
  return 0;
}

int lsx_dsd_edge_predict_bits(const uint64_t *words, size_t n,
    lsx_dsd_edge_side side, double *out, size_t nout, double *work)
{
  return lsx_dsd_edge_predict_bits_help(words, n, side, out, nout, work, NULL);
}

int lsx_dsd_edge_predict_bits_help(const uint64_t *words, size_t n,
    lsx_dsd_edge_side side, double *out, size_t nout, double *work, lsx_dsd_edge_help *help)
{
  /* Noise-shaped bitstream: deep model first. */
  static const double ridges[] = {1e-18, 1e-15, 1e-12, 1e-9};
  double seed[LSX_DSD_EDGE_ORDER];
  unsigned m, k;
  size_t i;
  if (!words || !out || !work || n < LSX_DSD_EDGE_MIN) return 0;
  m = order_for(n, LSX_DSD_EDGE_ORDER);
  /* The taper is symmetric, so the forward order serves both sides. */
  for (i = 0; i < n; ++i)
    work[i] = ((words[i >> 6] >> (i & 63u)) & 1u ? 1.0 : -1.0) * taper(i, n);
  for (k = 0; k < m; ++k) {
    /* END: last m samples, oldest first. START: first m samples reversed. */
    i = side == LSX_DSD_EDGE_END ? n - m + k : (size_t)(m - 1 - k);
    seed[k] = (words[i >> 6] >> (i & 63u)) & 1u ? 1.0 : -1.0;
  }
  return predict(n, m, seed, out, nout, work, 1.0, LSX_DSD_EDGE_BOUND, ridges,
                 sizeof(ridges) / sizeof(ridges[0]), help); /* +/-1 history */
}

int lsx_dsd_edge_predict_f64(const double *x, size_t n, size_t stride,
    lsx_dsd_edge_side side, double *out, size_t nout, double *work)
{
  static const double ridges[] = {1e-10, 1e-7, 1e-4};
  double seed[LSX_DSD_EDGE_ORDER_PCM], ms, e = 0;
  unsigned m, k;
  size_t i;
  if (!x || !out || !work || !stride || n < LSX_DSD_EDGE_MIN_PCM) return 0;
  for (i = 0; i < n; ++i)
    if (!(x[i * stride] <= LSX_DSD_EDGE_BOUND_PCM && x[i * stride] >= -LSX_DSD_EDGE_BOUND_PCM))
      return 0;
  m = order_for(n, LSX_DSD_EDGE_ORDER_PCM);
  for (i = 0; i < n; ++i) e += x[i * stride] * x[i * stride];
  ms = e / (double)n;
  for (i = 0; i < n; ++i) work[i] = x[i * stride] * taper(i, n);
  for (k = 0; k < m; ++k)
    seed[k] = x[(side == LSX_DSD_EDGE_END ? n - m + k : (size_t)(m - 1 - k)) * stride];
  return predict(n, m, seed, out, nout, work, ms, LSX_DSD_EDGE_BOUND_PCM, ridges,
                 sizeof(ridges) / sizeof(ridges[0]), NULL);
}
