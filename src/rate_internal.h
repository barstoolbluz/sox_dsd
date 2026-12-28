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
 * The policy is fixed at creation and preserved by checkpoints. */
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
sox_dsd_status_t lsx_rate_f64_finish_pair(lsx_rate_f64_t *,uint64_t,lsx_rate_pair *,size_t *);
typedef struct lsx_rate_f64_checkpoint lsx_rate_f64_checkpoint;
int lsx_rate_f64_save(const lsx_rate_f64_t *, lsx_rate_f64_checkpoint **);
/* Ordered batch only: previous is the immediately preceding successful
 * save of this same core. Keep every slot alive until one restoration or
 * discard; restoring any slot invalidates its shared storage group. */
int lsx_rate_f64_save_after(const lsx_rate_f64_t *, lsx_rate_f64_checkpoint **,
    const lsx_rate_f64_checkpoint *previous);
void lsx_rate_f64_restore(lsx_rate_f64_t *, lsx_rate_f64_checkpoint *);
void lsx_rate_f64_checkpoint_destroy(lsx_rate_f64_checkpoint *);
void lsx_rate_f64_destroy(lsx_rate_f64_t *);
int lsx_rate_f64_restore_ready(const lsx_rate_f64_t *, const lsx_rate_f64_checkpoint *);
size_t lsx_rate_f64_checkpoint_bytes(const lsx_rate_f64_checkpoint *);
size_t lsx_rate_f64_checkpoint_copied(const lsx_rate_f64_checkpoint *);
size_t lsx_rate_f64_checkpoint_required(const lsx_rate_f64_t *,
    const lsx_rate_f64_checkpoint *, const lsx_rate_f64_checkpoint *);
#endif
