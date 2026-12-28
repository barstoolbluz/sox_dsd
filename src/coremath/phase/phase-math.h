/* Private binary64 nonlinear-phase filter setup; not a public API. */
#ifndef SOX_DSD_PHASE_MATH_H
#define SOX_DSD_PHASE_MATH_H
#if PCM_F64_NATIVE_ENABLED
#if defined(__FAST_MATH__) || (defined(__FINITE_MATH_ONLY__) && __FINITE_MATH_ONLY__)
#error Phase math requires strict binary64 arithmetic
#endif
#if !defined(__SIZEOF_INT128__) || !defined(__BYTE_ORDER__)
#error Phase math requires 128-bit integer support and known byte order
#endif
#if defined(__GNUC__) || defined(__clang__)
#define DSD_PHASE_PRIVATE __attribute__((visibility("hidden")))
#else
#define DSD_PHASE_PRIVATE
#endif
DSD_PHASE_PRIVATE double dsd_phase_exp(double);
DSD_PHASE_PRIVATE double dsd_phase_log(double);
DSD_PHASE_PRIVATE double dsd_phase_atan2(double, double);
#undef DSD_PHASE_PRIVATE
#endif
#endif
