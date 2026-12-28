/* Private legacy-compatible math. LGPL-2.1-or-later; see README.md.
 * Never dispatch on CPU features or use host libm transcendental functions.
 * The legacy functions evaluated in nearest-even and restored rounding.
 * Native DSD already admits only the strict FP environment. */
#include "soxconfig.h"
#if PCM_F64_NATIVE_ENABLED
#include "legacy-trig.h"
#include "legacy-trig-i.h"
#include <limits.h>
#if CHAR_BIT != 8 || FLT_RADIX != 2 || DBL_MANT_DIG != 53 || \
    DBL_MIN_EXP != -1021 || DBL_MAX_EXP != 1024 || FLT_EVAL_METHOD != 0
#error Unsupported legacy-compatible binary64 arithmetic model
#endif
static int enter_nearest(int *saved)
{
  *saved = fegetround();
  if (*saved == FE_TONEAREST) return 1;
  if (*saved < 0 || fesetround(FE_TONEAREST)) {errno = EDOM; return 0;}
  return 1;
}
static int leave_nearest(int saved)
{
  if (saved != FE_TONEAREST && fesetround(saved)) {errno = EDOM; return 0;}
  return 1;
}
double dsd_compat_sin(double x)
{
  int saved;
  if (!enter_nearest(&saved)) return NAN;
  double result = compat_sin(x);
  return leave_nearest(saved) ? result : NAN;
}
double dsd_compat_cos(double x)
{
  int saved;
  if (!enter_nearest(&saved)) return NAN;
  double result = compat_cos(x);
  return leave_nearest(saved) ? result : NAN;
}
void dsd_compat_sincos(double x, double *s, double *c)
{
  int saved;
  double sv, cv;
  if (!enter_nearest(&saved)) {*s = *c = NAN; return;}
  compat_sincos(x, &sv, &cv);
  if (!leave_nearest(saved)) sv = cv = NAN;
  *s = sv; *c = cv;
}
#endif
