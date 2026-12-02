#ifndef SDM7_VIABILITY_H
#define SDM7_VIABILITY_H
#include "sdm7.h"
#define VMAX_H 64
#define VMAX_W 64
/* Prefix beam, actual future input. Seven filter coordinates. Path history is
 * temporary, initialized from externally observed bit history. Exhaustion fails. */
typedef struct {
    int horizon, width;
    double terminal, dcpen, dc_cap, q_cap, energy_cap;
    double L[7][7], dc[7];
} sdm7_viability;
int sdm7_run_viability(const sdm7_coeff *, const sdm7_viability *, sdm7_state *, const double *, double, int8_t *, size_t, sdm7_stats *);
#endif
