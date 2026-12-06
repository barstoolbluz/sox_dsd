#ifndef LSX_SDM1024_NATIVE_H
#define LSX_SDM1024_NATIVE_H
#include "../dsd_sdm1024.h"
typedef lsx_sdm1024_config Config;
typedef lsx_sdm1024_state State;
/* Frozen R6/R10 generic legacy runaway caps, not a certified invariant. */
static const double caps[8]={0x1p10,0x1p12,0x1p15,0x1p18,0x1p21,0x1p24,0x1p27,0x1p30};
#endif
