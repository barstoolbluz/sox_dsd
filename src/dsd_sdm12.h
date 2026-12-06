/* Private native-rate streaming adapter for the frozen R16 encoder.
 * Input is binary64, +/-0.5 inclusive. Output is signed one-bit samples.
 * All nonterminal commits are aligned to the frozen 32-sample stride.
 * The caller owns the stream and serializes its operations; independent
 * streams may run concurrently. No borrowed buffers survive a call. */
#ifndef LSX_DSD_SDM12_H
#define LSX_DSD_SDM12_H
#include "sdm12/predictive/beam12.h"
#define LSX_SDM12_LOOKAHEAD 63u
#define LSX_SDM12_BLOCK 32768u
#define LSX_SDM12_CONTROLLER 1u /* lower ultrasonic residual */
#define LSX_SDM12_CONTROLLER_ID "dfeb6e98b0c31cb97e2a8792d25d15a64b21f87071e585a6fce9f0d1b745f647"
typedef struct lsx_sdm12_stream lsx_sdm12_stream;
/* scalar=1 is the portable reference; scalar=0 uses R16 dispatch.
 * channel and channels identify potentially concurrent streams; serial
 * callers pass 0 and 1 to reuse the creator's permitted physical cores. */
int lsx_sdm12_stream_create(unsigned controller, unsigned workers,
    unsigned channel, unsigned channels, int scalar, lsx_sdm12_stream **);
void lsx_sdm12_stream_destroy(lsx_sdm12_stream *);
/* Explicit alternate allocation for two quiescent, freshly created native
 * stereo streams. Per-call admission checks the actual team thread mask.
 * Set active only around the owned synchronous channel call. */
int lsx_sdm12_stream_prepare_pair(lsx_sdm12_stream *,lsx_sdm12_stream *);
int lsx_sdm12_stream_pair_ready(const lsx_sdm12_stream *);
void lsx_sdm12_stream_pair_active(lsx_sdm12_stream *,int);
/* Quiescent transaction scratch for a workerless or explicitly paired
 * stream. Preserve the request and reports. Restore is allocation-free. */
size_t lsx_sdm12_stream_checkpoint_bytes(void);
int lsx_sdm12_stream_checkpoint_safe(const lsx_sdm12_stream *);
int lsx_sdm12_stream_save(const lsx_sdm12_stream *, lsx_sdm12_stream **);
void lsx_sdm12_stream_restore(lsx_sdm12_stream *, const lsx_sdm12_stream *);
size_t lsx_sdm12_stream_pending(const lsx_sdm12_stream *);
/* Feed up to the bounded queue's free space, returning consumption in *n. */
int lsx_sdm12_stream_push(lsx_sdm12_stream *, const double *, size_t *n);
/* Finalize once, optionally supplying 63 diagnostic continuation words.
 * NULL means a finite stream extended by zeros; they are never emitted. */
int lsx_sdm12_stream_end(lsx_sdm12_stream *, const double *tail);
/* Produce up to *n bits, returning the actual count; zero is a legitimate
 * need-input or drained result, distinguished by stream_done(). */
int lsx_sdm12_stream_read(lsx_sdm12_stream *, int8_t *, size_t *n);
int lsx_sdm12_stream_done(const lsx_sdm12_stream *);
size_t lsx_sdm12_stream_space(const lsx_sdm12_stream *);
const char *lsx_sdm12_stream_backend(const lsx_sdm12_stream *);
int lsx_sdm12_stream_state(const lsx_sdm12_stream *, BeamState *);
/* Min/max actual workers for calls of >=4096 committed samples, excluding
 * intentionally serial short tails. If no such call ran, both are zero. */
void lsx_sdm12_stream_workers(const lsx_sdm12_stream *, unsigned *min,
    unsigned *max, uint64_t *calls);
const char *lsx_sdm12_stream_shortfall_reason(const lsx_sdm12_stream *);
#endif
