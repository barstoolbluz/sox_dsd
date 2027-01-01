/* Private binary64 interface to rate.c's existing FIR backend (P07).
 * This is not a public SoX effect.  A context owns its FIFO state and may share immutable coefficients within a job;
 * Finite-stream final count is specified by the caller. */
#ifndef LSX_RATE_INTERNAL_H
#define LSX_RATE_INTERNAL_H
#include "sox_dsd.h"
#include <stddef.h>
#include <stdint.h>
typedef struct lsx_rate_f64 lsx_rate_f64_t;
typedef struct {
  uint32_t input_hz, output_hz;
  double rejection_db;
  double bandwidth_0db_pct;
  unsigned phase_percent;
} lsx_rate_f64_config;
sox_dsd_status_t lsx_rate_f64_create(const lsx_rate_f64_config *, lsx_rate_f64_t **);
/* Preserve each DFT stage's block grid across a leading decode continuation. */
sox_dsd_status_t lsx_rate_f64_align_decode_prefix(lsx_rate_f64_t *, uint64_t);
/* Encoder-only opt-in: process may consume zero while filling output.
 * The policy is fixed at creation. */
sox_dsd_status_t lsx_rate_f64_create_paced(const lsx_rate_f64_config *, lsx_rate_f64_t **);
/* Legacy effect scheduling only: retain legacy phase arithmetic. */
sox_dsd_status_t lsx_rate_f64_create_legacy_effect(const lsx_rate_f64_config *, lsx_rate_f64_t **);
/* Maximum source zero frames (including the last complete batch) for
 * a finite legacy job. Returns zero on unrepresentable arithmetic. */
int lsx_rate_f64_legacy_padding(const lsx_rate_f64_t *,uint64_t accepted,
    uint64_t target,uint64_t *frames);
/* Job-owner serialized initialization/destruction; same pristine paced
 * configuration, independent mutable storage and shared immutable coefs. */
sox_dsd_status_t lsx_rate_f64_clone_pristine(const lsx_rate_f64_t *,lsx_rate_f64_t **);
sox_dsd_status_t lsx_rate_f64_process(lsx_rate_f64_t *, const double *,
    size_t *input_frames, double *, size_t *output_frames);
sox_dsd_status_t lsx_rate_f64_finish(lsx_rate_f64_t *, uint64_t final_frames,
    double *, size_t *output_frames);
/* Paired finite integer-interpolation SRC. Reference passes through the
 * unchanged FFT; continued differs only within literal FIR reach.
 * Pair creation refuses stages without a supported exact correction. */
typedef struct { double reference, continued; } lsx_rate_pair;
sox_dsd_status_t lsx_rate_f64_create_pair(const lsx_rate_f64_config *,
    unsigned exact_encoder_clock, lsx_rate_f64_t **);
/* Unpaced paired SRC for the decoder; accepts lsx_rate_f64_align_decode_prefix. */
sox_dsd_status_t lsx_rate_f64_create_decoder_pair(const lsx_rate_f64_config *,
    lsx_rate_f64_t **);
sox_dsd_status_t lsx_rate_f64_process_pair(lsx_rate_f64_t *,const lsx_rate_pair *,
    size_t *,lsx_rate_pair *,size_t *);
void lsx_rate_f64_batch(lsx_rate_f64_t *,size_t);
size_t lsx_rate_f64_waiting(const lsx_rate_f64_t *);
sox_dsd_status_t lsx_rate_f64_finish_pair(lsx_rate_f64_t *,uint64_t,lsx_rate_pair *,size_t *);
/* The final stage of an integer interpolator as independent blocks. The
 * overlap-save grid of such a stage never moves, so block k of the stream
 * reads window words from its input at k * hop and gives kept outputs. A
 * caller that uses this interface must not use process and finish. */
typedef struct {
  size_t window,hop,kept,scratch; /* words; scratch per running thread */
} lsx_rate_f64_blocks;
/* 1 for a pristine paced, unpaired context with a final stage of that kind. */
int lsx_rate_f64_blocks_query(const lsx_rate_f64_t *,lsx_rate_f64_blocks *);
/* Append n words (NULL: zeros after the end) and run the earlier stages. */
sox_dsd_status_t lsx_rate_f64_feed(lsx_rate_f64_t *,const double *,size_t n);
size_t lsx_rate_f64_blocks_ready(const lsx_rate_f64_t *);
/* Copy (n - 1) * hop + window input words of the next n > 0 blocks. */
void lsx_rate_f64_blocks_take(lsx_rate_f64_t *,size_t n,double *);
/* n * kept outputs, times gain, from the words of blocks_take, at a multiple
 * of hop. Any number of threads may run blocks of one context while no one
 * feeds it. Returns the largest magnitude, or +inf if a word is not finite. */
double lsx_rate_f64_blocks_run(const lsx_rate_f64_t *,const double *,size_t n,double gain,
    double *output,double *scratch);
void lsx_rate_f64_destroy(lsx_rate_f64_t *);
#endif
