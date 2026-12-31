/* SoX DSD 2.0.0 certified switched-resonator modulators.
 * A thin rate dispatch over the frozen reference sources in resonator/,
 * which are vendored byte for byte with their certificates. Their
 * recurrences, coefficients, admission bound and recovery mode are used
 * unchanged; nothing here alters a decision. Not an installed ABI. */
#ifndef LSX_DSD_RESONATOR_H
#define LSX_DSD_RESONATOR_H
#include <stddef.h>
#include <stdint.h>
#include "resonator/dsd64/src/dsd64_iq.h"
#include "resonator/dsd128/src/dsd128_iq.h"
#include "dsd_sdm_lanes.h"

typedef struct {
  uint32_t native_hz;
  union {dsd64_iq dsd64; dsd128_iq dsd128;} u;
  lsx_sdm_lanes_fn lanes; /* sdm_lanes/, or NULL */
  lsx_sdm_mono_fn mono;   /* for one stream, or NULL */
} lsx_dsd_resonator;

/* Status codes are the kernels' own; both rates share one numbering. */
enum {
  LSX_DSD_RESONATOR_OK = DSD64_IQ_OK,
  LSX_DSD_RESONATOR_ARGUMENT = DSD64_IQ_ARGUMENT,
  LSX_DSD_RESONATOR_ENVIRONMENT = DSD64_IQ_ENVIRONMENT,
  LSX_DSD_RESONATOR_INPUT = DSD64_IQ_INPUT,
  LSX_DSD_RESONATOR_STATE = DSD64_IQ_STATE,
  LSX_DSD_RESONATOR_OVERFLOW = DSD64_IQ_OVERFLOW,
  LSX_DSD_RESONATOR_PROOF_BREACH = DSD64_IQ_PROOF_BREACH
};

int lsx_dsd_resonator_supported(uint32_t native_hz);
/* Exact certificate SHA-256 the kernel was generated from, or NULL. */
const char *lsx_dsd_resonator_identity(uint32_t native_hz);
int lsx_dsd_resonator_init(lsx_dsd_resonator *, uint32_t native_hz);
/* Unchecked production entry point, as certified: one signed bit per
 * native binary64 sample. All-or-nothing rejection of invalid input. */
int lsx_dsd_resonator_process(lsx_dsd_resonator *, const double *input,
    int8_t *output, size_t n);
/* The same decisions for one stream (r NULL) or two of one rate, by the
 * two-channel kernel: up to LSX_SDM_LANES_BLOCK samples that are finite and
 * inside the kernel's input bound. w: see dsd_sdm_lanes.h. Returns 0 with
 * nothing changed if lsx_dsd_resonator_process must do this block. */
int lsx_dsd_resonator_block(lsx_dsd_resonator *l, lsx_dsd_resonator *r,
    const double *x, const double *y, size_t n, uint64_t *w);
void lsx_dsd_resonator_counters(const lsx_dsd_resonator *,
    uint64_t *recovery_entries, uint64_t *recovery_steps);
#endif
