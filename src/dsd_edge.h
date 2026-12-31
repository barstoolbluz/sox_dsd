/* Finite-stream edge continuation for the DSD decoder (binary64).
 *
 * A noise-shaped 1-bit stream that is cut off and extended with numeric zero
 * leaks its out-of-band modulator noise into the audio band near the cut.
 * This helper predicts the stream beyond an edge by linear prediction (LPC,
 * order up to 2048) from the nearest history of native decisions.
 *
 * A noise-shaped stream has its in-band noise some 190 dB or more below its
 * out-of-band noise, and the predictor must model that notch: leakage of the
 * strong out-of-band noise into it, or any white floor above it, puts the
 * prediction error into the audio band. Hence, unlike the sox_ng rate effect
 * (unwindowed autocorrelation, a -120 dB white floor from the 1 + 1e-12
 * term, order 512, double arithmetic):
 *   - the autocorrelation is taken over a tapered history (window
 *     (4t(1-t))^2, pure arithmetic) and summed in blocks whose sums are
 *     accumulated in double-double, so the summation error stays near
 *     1e-18 of the zero-lag value instead of 1e-14;
 *   - the Levinson-Durbin recursion runs in double-double (Dekker products,
 *     no FMA needed), so a white floor of 1e-18 is usable;
 *   - the order is 2048, which resolves the notch edge at DSD128 and above.
 * If a prediction fails validation, the floor is raised (1e-18, 1e-15, 1e-12,
 * 1e-9) before giving up.
 *
 * The input is exact (native decisions), and all summation orders are fixed
 * in the source; the result does not depend on the FIR kernel tier, the
 * compiler or the CPU.
 *
 * Output order is outward from the edge: out[0] is the sample next to the
 * edge (after the last sample for LSX_DSD_EDGE_END, before the first one for
 * LSX_DSD_EDGE_START), out[1] the one after it, and so on.
 * Return 1 on success. Return 0 if the history is too short or no
 * prediction passes validation (every value finite and within
 * +/-LSX_DSD_EDGE_BOUND (PCM: +/-LSX_DSD_EDGE_BOUND_PCM), mean square at most
 * LSX_DSD_EDGE_ENERGY times the history's mean square); the caller then keeps
 * numeric zero. Large values are normal for a bitstream: next to an idle-like
 * limit cycle of the modulator the prediction reached +/-23 (out-of-band
 * content that the decimation filter removes), and a +/-8 bound rejected such
 * correct predictions, forcing a coarser floor or numeric zero (-135 dBFS on
 * one DSD256 cut). The checks reject growth, not size.
 * Work storage is supplied by the caller; no allocation, no libm.
 */
#ifndef LSX_DSD_EDGE_H
#define LSX_DSD_EDGE_H

#include <stddef.h>
#include <stdint.h>

/* Optional helpers for one prediction at a time. begin offers tasks to other
 * threads; end runs those that no one took and waits for the rest. */
typedef struct lsx_dsd_edge_help lsx_dsd_edge_help;
struct lsx_dsd_edge_help {
  unsigned threads;                    /* that could work, the caller included */
  void (*begin)(lsx_dsd_edge_help *, void (*task)(void *, unsigned), void *context,
      unsigned tasks);
  void (*end)(lsx_dsd_edge_help *);
};

#define LSX_DSD_EDGE_ORDER 2048u  /* maximum LPC order */
#define LSX_DSD_EDGE_MIN 64u      /* minimum history samples for a prediction */
#define LSX_DSD_EDGE_BOUND 64.0   /* bitstream: reject any value beyond +/-64 */
#define LSX_DSD_EDGE_BOUND_PCM 8.0 /* PCM: history and prediction within +/-8 */
#define LSX_DSD_EDGE_ENERGY 4.0   /* ... or a mean square above 4x the history's */
#define LSX_DSD_EDGE_MAX_HISTORY 262144u /* cap on the history length (samples) */

typedef enum { LSX_DSD_EDGE_END = 0, LSX_DSD_EDGE_START = 1 } lsx_dsd_edge_side;

/* Work buffer for a history of up to nhist samples and nout predictions:
 * tapered history[nhist], autocorrelation (double-double) 2 x [ORDER+1],
 * Levinson scratch (double-double) 2 x [ORDER+1] and 2 x [ORDER],
 * lpc[ORDER], extrapolation[ORDER + nout]. */
static inline size_t lsx_dsd_edge_work_doubles(size_t nhist, size_t nout)
{
  return nhist + 4 * ((size_t)LSX_DSD_EDGE_ORDER + 1) +
         4 * (size_t)LSX_DSD_EDGE_ORDER + nout;
}

/* History of n native decisions, packed little-endian by bit index
 * (bit i is (words[i >> 6] >> (i & 63)) & 1, i = 0 oldest); value 1 -> +1.0,
 * 0 -> -1.0. */
int lsx_dsd_edge_predict_bits(const uint64_t *words, size_t n,
    lsx_dsd_edge_side side, double *out, size_t nout, double *work);
/* The same values; help may be NULL. */
int lsx_dsd_edge_predict_bits_help(const uint64_t *words, size_t n,
    lsx_dsd_edge_side side, double *out, size_t nout, double *work, lsx_dsd_edge_help *help);

/* History of n binary64 samples x[i * stride], i = 0 oldest (PCM, for the
 * rate effect's edge extension). Order at most LSX_DSD_EDGE_ORDER_PCM;
 * white floor 1e-10, then 1e-7, 1e-4 (PCM carries its own quantization
 * floor, and a moderate floor keeps the model well conditioned). */
#define LSX_DSD_EDGE_ORDER_PCM 512u
#define LSX_DSD_EDGE_MIN_PCM 3u   /* as the sox_ng rate effect: order >= 1 */
int lsx_dsd_edge_predict_f64(const double *x, size_t n, size_t stride,
    lsx_dsd_edge_side side, double *out, size_t nout, double *work);

#endif
