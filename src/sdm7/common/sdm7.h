#ifndef SDM7_H
#define SDM7_H
#include <stdint.h>
#include <stddef.h>
/* Seven persistent filter states. All coefficients are binary64.
 * Runtime history is observation only; it does not affect the quantizer. */
typedef struct { double c[4][4]; } sdm7_coeff;
typedef struct { double s[7]; } sdm7_state;
typedef struct {
    uint64_t samples, ones, population_violations, nonfinite, excursion;
    uint32_t history;
    double peak[7], peak_q, peak_e;
} sdm7_stats;
/* x NULL -> DC; out NULL -> discard output. Return 0 success, -1 invalid
 * environment/input, 1 numerical failure. No clamp or recovery. */
int sdm7_run(const sdm7_coeff *, sdm7_state *, const double *x, double dc,
             int8_t *out, size_t n, sdm7_stats *stats);
/* Benchmark kernel, equivalent arithmetic, no telemetry; input checked by caller. */
void sdm7_encode(const sdm7_coeff *, sdm7_state *, const double *, double, int8_t *, size_t);
int sdm7_fp_ok(void);
#endif
