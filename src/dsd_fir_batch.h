/* Block forms of the per-sample steps of the DSD paths.
 * Several FIR outputs per call, word for word equal to one scalar call per
 * output. The vector lanes run across outputs, so every output keeps the
 * reference kernel's order: center first, then the outer pairs inwards. */
#ifndef LSX_DSD_FIR_BATCH_H
#define LSX_DSD_FIR_BATCH_H
#include <stddef.h>

#define LSX_DSD_FIR_RUN 256 /* largest n of one call */

/* Resampler stages of rate.c, groups of outputs only; the caller does the
 * rest. poly: rate_poly_fir0.h from position *at (input * phases + phase),
 * which is advanced; outputs whose first input is below inputs. outwards:
 * rate_half_fir.h, x being the center of the first output. */
size_t lsx_dsd_poly_run(const double *coefs, unsigned n, unsigned phases, unsigned step,
    unsigned *at, const double *x, size_t inputs, double *out);
size_t lsx_dsd_outwards_run(const double *h, unsigned taps, const double *x, size_t n, double *out);
/* out[k] = lsx_dsd_fir_scalar(h, taps, s + k, 0), k < n. */
void lsx_dsd_fir_run(const double *h, size_t taps, const double *s, size_t n,
    double *out, int avx);
/* out[k] = lsx_dsd_fir_halfband57(h, s + 2 * k), k < n. */
void lsx_dsd_fir_halfband57_run(const double *h, const double *s, size_t n,
    double *out, int avx);
/* x[k] *= gain. */
void lsx_dsd_scale_run(double *x, size_t n, double gain);
/* The largest |x[k]| and floor, or +inf if any x[k] is not finite. */
double lsx_dsd_abs_max(const double *x, size_t n, double floor);
/* 1 if this process may execute AVX (CPU and OS). */
int lsx_dsd_fir_run_avx(void);
#endif
