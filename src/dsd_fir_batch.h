/* Block forms of the per-sample steps of the DSD paths.
 * Several FIR outputs per call, word for word equal to one scalar call per
 * output. The vector lanes run across outputs, so every output keeps the
 * reference kernel's order: center first, then the outer pairs inwards. */
#ifndef LSX_DSD_FIR_BATCH_H
#define LSX_DSD_FIR_BATCH_H
#include <stddef.h>

#define LSX_DSD_FIR_RUN 256 /* largest n of one call */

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
