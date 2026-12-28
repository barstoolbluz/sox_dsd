/* Private deterministic binary64 trigonometry for shared DSD rate setup.
 * The paired function deliberately preserves the legacy paired rounding,
 * which need not match separate calls. See dsd_compat_math/README.md. */
#ifndef LSX_DSD_COMPAT_TRIG_H
#define LSX_DSD_COMPAT_TRIG_H
#if PCM_F64_NATIVE_ENABLED
double dsd_compat_sin(double);
double dsd_compat_cos(double);
void dsd_compat_sincos(double, double *, double *);
#endif
#endif
