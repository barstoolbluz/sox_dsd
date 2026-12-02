/* Namespace the imported ABI. The included controller source is unmodified. */
#define sdm7_fp_ok lsx_portable_fp_ok
#define sdm7_run lsx_portable_run
#define sdm7_run_predict lsx_portable_run_predict
#define sdm7_encode lsx_portable_encode
#define sdm7_encode_predict lsx_portable_encode_predict
#define sdm7_run_block lsx_portable_run_block
#define sdm7_run_viability lsx_portable_run_viability
#define sdm7_run_overlap lsx_portable_run_overlap
#define sdm7_r9_spec_create lsx_portable_r9_spec_create
#define sdm7_r9_spec_destroy lsx_portable_r9_spec_destroy
#define sdm7_r9_spec_stats lsx_portable_r9_spec_stats
#define sdm7_r9_spec_run lsx_portable_r9_spec_run
#define SDM7_VIABILITY_FAST 1
#include "common/sdm7.c"

#include "common/pinned.inc"
/* Final partial commit: use the same exact independent-path recurrence,
 * ranking and constraints, with horizon equal to the actual remainder.
 * No synthetic input or output, and no speculative state is committed. */
int lsx_sdm7_partial(sdm7_state *state, sdm7_stats *stats,
    const double *in, int8_t *out, size_t n)
{
    sdm7_viability p = pinned_p;
    uint64_t bits;
    int rc;
    if (!sdm7_fp_ok() || !state || !stats || !in || !out || !n || n >= 64)
        return -1;
    for (size_t j = 0; j < n; ++j)
        if (!isfinite(in[j]) || fabs(in[j]) > .5) return -1;
    p.horizon = (int)n;
    rc = viable_plan_overlap(&pinned_c, &p, state->s, in, 0., stats, &bits);
    if (rc) return rc;
    for (size_t j = 0; j < n; ++j) {
        double q = quantizer_input(state->s, in[j]), e;
        int y = (bits >> j) & 1u ? 1 : -1;
        advance(&pinned_c, state->s, q, y, &q, &e);
        if (observe(state->s, q, e, y, stats)) return 1;
        out[j] = (int8_t)y;
    }
    return 0;
}
