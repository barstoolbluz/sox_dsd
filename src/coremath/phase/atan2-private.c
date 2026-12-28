/* Private phase setup only; upstream notices in included source. */
#include "soxconfig.h"
#if PCM_F64_NATIVE_ENABLED
#include "phase-math.h"
#define cr_atan2 dsd_phase_atan2
#include "atan2/atan2.c"
#endif
