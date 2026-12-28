/* Private phase setup only; upstream notices in included source. */
#include "soxconfig.h"
#if PCM_F64_NATIVE_ENABLED
#include "phase-math.h"
#define cr_exp dsd_phase_exp
#include "exp/exp.c"
#endif
