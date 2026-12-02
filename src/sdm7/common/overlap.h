#ifndef SDM7_OVERLAP_H
#define SDM7_OVERLAP_H
#include "viability.h"
/* R3 research ABI. For non-NULL x, available is the number of valid input
 * samples starting at x, including any lookahead after the n committed
 * samples. n must be a multiple of 64; horizon is in [64,128]. Nonfinal
 * calls require available >= n + horizon - 64. Final calls may shorten the
 * final plan to actual available input. NULL x denotes constant dc with
 * known future samples; available >= n is still required. Output may be
 * NULL. Tables, buffer capacities, and the initial state must be validated
 * by the caller. On return 2, no part of the failed block is committed;
 * earlier successful blocks remain committed. No recovery or override. */
int sdm7_run_overlap(const sdm7_coeff *, const sdm7_viability *, sdm7_state *,
                    const double *, double, int8_t *, size_t n,
                    size_t available, int final, sdm7_stats *);
#endif
