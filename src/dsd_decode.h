/* P06 private native-bit-to-intermediate-F64 reconstruction engine.
 * Unlike P07's public decoder, no arbitrary-ratio SRC or graph wiring exists. */
#ifndef LSX_DSD_DECODE_H
#define LSX_DSD_DECODE_H

#include "dsd.h"
#include "sox_dsd.h"
#include <stddef.h>
#include <stdint.h>

#define LSX_DSD_RECONSTRUCTION_MAX_CHANNELS 64u

typedef struct lsx_dsd_reconstruction lsx_dsd_reconstruction;

typedef struct {
  uint32_t native_hz, intermediate_hz;
  unsigned channels, stages, factor;
  unsigned taps[8], phases[8];
  uint64_t delay_native_frames, discard_frames;
  size_t allocated_bytes; /* current owned heap storage, including alignment */
} lsx_dsd_reconstruction_info;

/* P06-P17 private mastering/wideband engine; P17 high-rate is experimental.
 * Input is interleaved canonical native bits: +/-SOX_SAMPLE_MAX.
 * Output is interleaved doubles in theoretical +/-1 native full-scale.
 * On entry frame counts are capacities; on return actual counts.
 * NEED_OUTPUT never consumes input if output capacity was zero.
 * BAD_ARGUMENT and NUMERIC_ERROR latch until destroy; repeated finish after
 * DONE returns DONE with zero frames. At a verified periodic balanced idle
 * endpoint (64 native decisions), extend its phase; otherwise use linear
 * prediction where available, or numeric zero. Channels: 1..64 (the public
 * decoder admission domain).
 */
sox_dsd_status_t lsx_dsd_reconstruction_create(
    uint32_t native_hz, lsx_dsd_decode profile, unsigned channels,
    lsx_dsd_reconstruction **out);
/* Existing create is source/ABI stable. The internal variant carries the
 * caller's optional per-context override (ahead of environment selection). */
sox_dsd_status_t lsx_dsd_reconstruction_create_kernel(
    uint32_t native_hz, lsx_dsd_decode profile, unsigned channels,
    const char *kernel_fir, lsx_dsd_reconstruction **out);
/* Private numeric-zero R15 boundary, before input and without decoder SRC. */
sox_dsd_status_t lsx_dsd_reconstruction_reference_boundary(lsx_dsd_reconstruction *);
/* Edge-only reference: equal filter state, and copy of the mutable state. */
int lsx_dsd_reconstruction_state_equal(const lsx_dsd_reconstruction *,
    const lsx_dsd_reconstruction *);
sox_dsd_status_t lsx_dsd_reconstruction_copy_state(lsx_dsd_reconstruction *,
    lsx_dsd_reconstruction *);
/* Cascade outputs between the edges, computed apart from the decoder: the
 * filters have finite memory, so a stretch of decisions and what comes
 * before it give the same words. See dsd_decode.c. */
void lsx_dsd_reconstruction_ahead(lsx_dsd_reconstruction *, const double *out,
    size_t from, size_t to);
int lsx_dsd_reconstruction_ahead_shape(const lsx_dsd_reconstruction *,
    size_t *factor, size_t *unit, size_t *before, size_t *scratch);
void lsx_dsd_reconstruction_ahead_run(const lsx_dsd_reconstruction *,
    const uint8_t *bytes, size_t n, double *out, double *scratch);
struct lsx_dsd_edge_help;
void lsx_dsd_reconstruction_help(lsx_dsd_reconstruction *, struct lsx_dsd_edge_help *);
lsx_dsd_reconstruction *lsx_dsd_decoder_front(sox_dsd_decoder_t *);
void lsx_dsd_decoder_ahead(sox_dsd_decoder_t *, const double *out, size_t from, size_t to);
sox_dsd_status_t lsx_dsd_decoder_reference_boundary(sox_dsd_decoder_t *);
/* Zero-spill pairing: a paired decoder runs a numeric-zero reference
 * reconstruction in lock step (always for a non-identity SRC). */
sox_dsd_status_t lsx_dsd_decoder_create_paired(const sox_dsd_decode_options_t *,
    sox_dsd_decoder_t **);
int lsx_dsd_decoder_paired(const sox_dsd_decoder_t *);
/* One member of a one-decoder-per-channel group (dsd_f64_decode.c): its
 * report states the group's channel count, and it writes no diagnostics,
 * because another thread than the coordinator may run it. */
void lsx_dsd_decoder_set_member(sox_dsd_decoder_t *, unsigned channels);
/* Nonzero once the reference is parked; gives the native frame of that. */
/* The counts that sox_dsd_decoder_report gives from now on. */
void lsx_dsd_decoder_report_at(sox_dsd_decoder_t *, uint64_t native, uint64_t pcm);
int lsx_dsd_decoder_parked(const sox_dsd_decoder_t *, uint64_t *native_frame);
sox_dsd_status_t lsx_dsd_decoder_process_ref(sox_dsd_decoder_t *,
    const sox_sample_t *, size_t *, double *, double *, size_t *);
sox_dsd_status_t lsx_dsd_decoder_process_packed_ref(sox_dsd_decoder_t *,
    const sox_dsd_packed_block_t *, size_t, size_t *, double *, double *, size_t *);
sox_dsd_status_t lsx_dsd_decoder_finish_ref(sox_dsd_decoder_t *,
    double *, double *, size_t *);
/* Private read-only introspection for context-selection regression tests. */
const char *lsx_dsd_reconstruction_kernel_name(const lsx_dsd_reconstruction *);
const char *lsx_dsd_decoder_kernel_name(const sox_dsd_decoder_t *);
sox_dsd_status_t lsx_dsd_reconstruction_process(
    lsx_dsd_reconstruction *, const sox_sample_t *bits, size_t *input_frames,
    double *pcm, size_t *output_frames);
/* P16: same FIR state and phase clocks, packed-byte first-stage input. */
sox_dsd_status_t lsx_dsd_reconstruction_process_packed(
    lsx_dsd_reconstruction *, const sox_dsd_packed_block_t *, size_t start,
    size_t *input_frames, double *pcm, size_t *output_frames);
sox_dsd_status_t lsx_dsd_reconstruction_finish(
    lsx_dsd_reconstruction *, double *pcm, size_t *output_frames);
sox_dsd_status_t lsx_dsd_reconstruction_info_get(
    const lsx_dsd_reconstruction *, lsx_dsd_reconstruction_info *);
void lsx_dsd_reconstruction_destroy(lsx_dsd_reconstruction *);
/* Native clock capacity after reserving both requested continuations.
 * Query after any successful edge-frame setup, before processing input. */
uint64_t lsx_dsd_reconstruction_real_frame_limit(const lsx_dsd_reconstruction *);
/* Optional, before the first input: emit pre_frames extra samples before the
 * first centered sample and post_frames after the last one (only for a
 * nonempty stream), from the same edge continuations that fill the filter
 * support (idle cycle, linear prediction or numeric zero, per channel). The
 * extra samples are centered at native times -pre_frames * D .. -D and
 * ceil(N/D) * D .. (ceil(N/D) + post_frames - 1) * D. Default 0 and 0. */
sox_dsd_status_t lsx_dsd_reconstruction_set_edge_frames(
    lsx_dsd_reconstruction *, uint64_t pre_frames, uint64_t post_frames);

#endif
