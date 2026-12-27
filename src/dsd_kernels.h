/* P11 internal runtime-kernel interface. Not installed and not an ABI change.
 * All kernel implementations are built with contraction disabled. */
#ifndef LSX_DSD_KERNELS_H
#define LSX_DSD_KERNELS_H

#include <stddef.h>
#include <stdint.h>
#include "sdm.h"

/* The P06 one-window scalar reference remains callable on every host.
 * Oldest input sample is s[0], newest s[taps-1]. Odd tap count; center
 * first, then outer symmetric pairs in increasing index order. */
/* Internal production-bank specialization. Reads only s[0..56]; h must
 * be the reconstruction graph's 57-tap half-band bank. Fixed scalar order. */
double lsx_dsd_fir_halfband57(const double *h, const double *s);

double lsx_dsd_fir_scalar(const double *coeff, size_t taps,
                          const double *samples, int halfband);

/* A block reads windows rooted at input + i*stride (0<=i<frames), each
 * exactly taps doubles. Therefore the highest address read is
 * input[(frames-1)*stride+taps-1]. There are no speculative tail loads.
 * All inputs may be unaligned; output has exactly frames writable doubles.
 * The caller checks multiplication/addition overflow before supplying spans.
 * For frames==0 the pointers may be NULL and are never dereferenced.
 * FIR phase, history and endpoint completion remain caller-owned. */
typedef void (*lsx_dsd_fir_block_fn)(const double *coeff, size_t taps,
    const double *input, size_t frames, size_t stride, int halfband,
    double *output);
typedef double (*lsx_dsd_fir_single_fn)(const double *, size_t,
    const double *, int);

/* Normal/guarded (non-trellis) SDM. One call owns an entire block; each
 * committed frame advances exactly one state bank, frame index and monitor.
 * On error, committed is set to the complete prefix, bad_coordinate when
 * applicable; the failing sample is never committed. The caller must not
 * write an audio block after a failure. The state/profile is per channel. */
typedef int (*lsx_dsd_sdm_block_fn)(sdm_normal_t *state,
    const double *input, size_t frames, sox_sample_t *output,
    size_t *committed, const double bounds[8], unsigned *bad_coordinate,
    double envelope, double *peak);
/* Error codes are private to these block kernels. */
#define LSX_DSD_SDM_NONFINITE (-1)
#define LSX_DSD_SDM_BOUNDS    (-2)
#define LSX_DSD_SDM_OVERLOAD  (-3)
#define LSX_DSD_SDM_FRAME_LIMIT (-4)

enum lsx_dsd_kernel_family { LSX_DSD_FIR = 1, LSX_DSD_SDM = 2 };
/* AVX512VL: the AVX-512 tier is compiled for AVX-512F only, but GCC (seen
 * with 14.4 and 16.2) still emits EVEX.256 VINSERTF32X4, an AVX-512VL
 * instruction, when it builds a 256-bit vector from two 128-bit halves. The tier is
 * therefore selected only with AVX512VL as well (every AVX-512 CPU except
 * Xeon Phi has it). */
enum lsx_dsd_kernel_feature { LSX_DSD_CPU_SSE2 = 1, LSX_DSD_CPU_AVX1 = 2,
  LSX_DSD_CPU_AVX2 = 4, LSX_DSD_CPU_FMA = 8,
  LSX_DSD_CPU_AVX512F = 16, LSX_DSD_CPU_AVX512VL = 32 };

typedef struct lsx_dsd_kernel {
  const char *name;
  unsigned required_features;
  lsx_dsd_fir_block_fn fir_block;
  lsx_dsd_fir_single_fn fir_single;
  lsx_dsd_sdm_block_fn sdm_block;
} lsx_dsd_kernel;

/* CPUID is injected for unit testing. Probes may return zero for a missing
 * leaf; max_leaf is checked before accessing leaf 1 or leaf 7. The XGETBV
 * callback is never invoked without all of XSAVE/OSXSAVE/AVX (leaf 1).
 * Non-x86 production builds return 0 without executing either instruction. */
typedef struct lsx_dsd_cpu_probe {
  void *opaque;
  unsigned (*cpuid)(void *opaque, unsigned leaf, unsigned subleaf,
                    unsigned regs[4]);
  uint64_t (*xgetbv)(void *opaque, unsigned index);
} lsx_dsd_cpu_probe;
unsigned lsx_dsd_features_probe(const lsx_dsd_cpu_probe *probe);
unsigned lsx_dsd_features_host(void);

/* requested is NULL or "auto", or a concrete "scalar", "sse2", "avx1", "avx2", "avx512".
 * If requested is NULL, the independent family environment variable is
 * read ONCE for this context: SOX_DSD_KERNEL_FIR / SOX_DSD_KERNEL_SDM.
 * The earlier LSX_DSD_FIR_KERNEL / LSX_DSD_SDM_KERNEL spellings are
 * compatibility aliases only, consulted if the matching SOX variable is unset.
 * Selection has no process-wide mutable cache. Unknown CPUs use scalar.
 * SDM auto selects an available exact vector tier, with CPU feature and
 * x87/excess-precision safeguards. A rate-aware entry point is used by the
 * normal PCM-to-DSD encoder; the legacy entry point has no rate hint.
 * Returns 0, -1 for invalid name/family, -2 for unavailable tier. On error
 * *out is NULL and the caller must reject context creation. */
int lsx_dsd_kernel_select(enum lsx_dsd_kernel_family family,
    const char *requested, const lsx_dsd_kernel **out);
/* Rate-aware reconstruction FIR selection. "lut" is an algorithmic tier,
 * not an ISA: the first three half-bands become one composite FIR applied
 * from packed bytes through lookup tables, and the remaining stages run as
 * block decimators whose lanes keep the scalar arithmetic order. Automatic
 * selection chooses it at DSD64 and DSD128 only; any rate accepts it when
 * forced. The rate-less entry points keep their established auto choice. */
int lsx_dsd_kernel_select_fir_rate(const char *requested,
    unsigned native_hz, const lsx_dsd_kernel **out);
int lsx_dsd_kernel_select_fir_rate_features(const char *requested,
    unsigned features, unsigned native_hz, const lsx_dsd_kernel **out);
/* Rate-aware SDM selection; honours the same environment-variable precedence
 * and the same explicit overrides as lsx_dsd_kernel_select. */
int lsx_dsd_kernel_select_sdm_rate(const char *requested,
    unsigned native_hz, const lsx_dsd_kernel **out);
int lsx_dsd_kernel_select_sdm_rate_features(const char *requested,
    unsigned features, unsigned native_hz, const lsx_dsd_kernel **out);
/* Same algorithm with injected capabilities, for deterministic tests. */
int lsx_dsd_kernel_select_features(enum lsx_dsd_kernel_family family,
    const char *requested, unsigned features, const lsx_dsd_kernel **out);

/* Link-visible candidates are referenced only from the baseline dispatcher.
 * AVX1 object is independently compiled without AVX2 or FMA, and never
 * entered without OSXSAVE/XCR0 checking. */
extern const lsx_dsd_kernel lsx_dsd_kernel_scalar;
/* FIR-only descriptor for the lut tier. Its block/single members are the
 * scalar reference so generic validity checks hold; the reconstruction
 * engine recognizes the descriptor and runs its own front end. */
extern const lsx_dsd_kernel lsx_dsd_kernel_lut;
#if defined(HAVE_DSD_SSE2)
extern const lsx_dsd_kernel lsx_dsd_kernel_sse2;
double lsx_dsd_fir_sse2_direct(const double *, size_t, const double *, int);
#endif
#if defined(HAVE_DSD_AVX1)
extern const lsx_dsd_kernel lsx_dsd_kernel_avx1;
double lsx_dsd_fir_avx1_direct(const double *, size_t, const double *, int);
#endif
#if defined(HAVE_DSD_AVX2)
extern const lsx_dsd_kernel lsx_dsd_kernel_avx2;
double lsx_dsd_fir_avx2_direct(const double *, size_t, const double *, int);
/* Edge prediction (dsd_edge.c). Each vector lane is one of the scalar code's
 * independent sums or elements, computed with the same operations in the
 * same order with a separate multiply and add (no FMA): results are
 * bit-identical to the scalar code.
 * autocorr: aut[k] + autl[k] (double-double) for k = 0 .. m, as the scalar
 * autocorr(): block b of lag k covers i in [k + 256 b, min(k + 256 b + 256, n)),
 * summed in four lanes (i - block start) mod 4, the remainder of a short block
 * added to lane 0; the block sum two_sum(s0 + s1, s2 + s3) is added to the
 * lag's double-double total in ascending b.
 * lev_dot: the groups of 8 of the Levinson sum sum_{j<i} c[j] a[i-j]
 * (double-double, c = ch + cl, a = ah + al): p[j mod 8] for j < 8 floor(i/8),
 * then q[l] = p[l] + p[l + 4] in qh, ql; returns 8 floor(i/8).
 * lev_update: c[j] += r c[i-1-j], c[i-1-j] += r c[j] (old values) for
 * j < 4 floor(floor(i/2) / 4); returns that bound.
 * extrapolate: for i = 0 .. nout - 1, the value v = the dot product of
 * y[i + k] * r[k], k < m, in sixteen partial sums s[k mod 16] over whole
 * groups of 16; then t[l] = (s[l] + s[l + 4]) + (s[l + 8] + s[l + 12]), the
 * remaining products added to t[0] in order, and v = -((t0 + t1) + (t2 + t3)).
 * A value outside [-bound, bound] (or NaN) stops the loop and returns its
 * index (*energy is then not written). Otherwise y[m + i] = out[i] = v;
 * returns nout with *energy += the v * v of all values, in order. */
void lsx_dsd_edge_autocorr_avx2(const double *y, size_t n, unsigned m,
                                double *aut, double *autl);
unsigned lsx_dsd_edge_lev_dot_avx2(const double *ch, const double *cl,
                                   const double *ah, const double *al, unsigned i,
                                   double *qh, double *ql);
unsigned lsx_dsd_edge_lev_update_avx2(double *ch, double *cl, unsigned i,
                                      double rh, double rl);
size_t lsx_dsd_edge_extrapolate_avx2(const double *r, unsigned m, double *y,
                                     double *out, size_t nout, double bound,
                                     double *energy);
#endif

#if defined(HAVE_DSD_AVX512)
extern const lsx_dsd_kernel lsx_dsd_kernel_avx512;
double lsx_dsd_fir_avx512_direct(const double *, size_t, const double *, int);
/* Edge prediction (dsd_edge.c): lsx_dsd_edge_extrapolate_avx2's contract,
 * bit-identical, twelve values at a time with 512-bit vectors (AVX-512F). */
size_t lsx_dsd_edge_extrapolate_avx512(const double *r, unsigned m, double *y,
                                       double *out, size_t nout, double bound,
                                       double *energy);
#endif

#if defined(__aarch64__) && defined(__ARM_NEON)
#define HAVE_DSD_EDGE_NEON 1
/* Edge prediction (dsd_edge.c) on aarch64 Advanced SIMD (dsd_edge_neon.c):
 * the contracts of the AVX2 edge kernels above, two lanes per vector,
 * bit-identical to the scalar code. One operation differs: the exact error
 * of a double-double product comes from one fused multiply-add instead of
 * Dekker's splitting; both give the same exact value. lev_update processes
 * j < 2 floor(floor(i/2) / 2) and returns that bound. */
void lsx_dsd_edge_autocorr_neon(const double *y, size_t n, unsigned m,
                                double *aut, double *autl);
unsigned lsx_dsd_edge_lev_dot_neon(const double *ch, const double *cl,
                                   const double *ah, const double *al, unsigned i,
                                   double *qh, double *ql);
unsigned lsx_dsd_edge_lev_update_neon(double *ch, double *cl, unsigned i,
                                      double rh, double rl);
size_t lsx_dsd_edge_extrapolate_neon(const double *r, unsigned m, double *y,
                                     double *out, size_t nout, double bound,
                                     double *energy);
#endif

#endif
