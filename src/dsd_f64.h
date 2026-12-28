/* Private fixed-shape PCM64 coordinator; no public libSoX effect ABI. */
#ifndef LSX_DSD_F64_H
#define LSX_DSD_F64_H
#include <stdio.h>
#include "sox_ng.h"
#include "pcm_f64.h"
#include "dsd_f64_decode.h"
#include "sox_dsd.h"
#include "rate_internal.h"
typedef enum {
  LSX_PRECISION_AUTO = 0, LSX_PRECISION_64, LSX_PRECISION_32
} lsx_precision_policy;

/* Query only getopts-populated state; never start the historical gain effect. */
int lsx_gain_plain_fixed(const sox_effect_t *effect, double *factor);

typedef struct {
  pcm_f64_format format;
  pcm_f64_failure failure;
  uint64_t input_frames, output_frames;
  double *gains;               /* one factor per operation, in source order */
  size_t gain_count;
  unsigned role_map[64];       /* output slot -> input slot */
  bool transformed, permuted, finished;
} lsx_dsd_f64_stream;

/* The first factor, when present, is the resolved input volume/replay gain.
 * The caller supplies all gain occurrences separately; identity factors are
 * retained for semantic accounting but do not multiply signed zero. */
pcm_f64_status lsx_dsd_f64_init(lsx_dsd_f64_stream *stream,
    const pcm_f64_format *format, const double *gains, size_t gain_count,
    const unsigned *role_map);
/* Borrowed, immutable input and caller-owned output: up to min(in,out) frames
 * per invocation. NEED_OUTPUT may accompany produced frames. No data is
 * buffered between calls; zero producer output is never interpreted as EOF. */
pcm_f64_progress lsx_dsd_f64_process(lsx_dsd_f64_stream *stream,
    pcm_f64_input input, pcm_f64_output output);
/* Explicit EOF, including when output capacity is zero. No tail in PCM-only
 * Phase 05A. Subsequent finish calls return DONE; process after finish fails. */
pcm_f64_progress lsx_dsd_f64_finish(lsx_dsd_f64_stream *stream,
    pcm_f64_output output);
void lsx_dsd_f64_destroy(lsx_dsd_f64_stream *stream);

/* Phase 07: finite interleaved IEEE754 binary64 source-rate spool. One
 * temporary file, checked offsets, bounded buffers and sticky errors.
 * No sample-rate conversion or gain is applied to stored words. */
typedef struct {
  FILE *file;
  uint32_t source_hz;
  unsigned channels;
  uint64_t frames,read_frames;
  pcm_f64_status error;
  bool sealed;
  uint64_t memory_file_bytes;
} lsx_dsd_f64_spool;
pcm_f64_status lsx_dsd_f64_spool_open(lsx_dsd_f64_spool *,uint32_t,unsigned);
pcm_f64_status lsx_dsd_f64_spool_open_pair(lsx_dsd_f64_spool *,uint32_t,unsigned);
pcm_f64_status lsx_dsd_f64_spool_append(lsx_dsd_f64_spool *,const double *,size_t);
pcm_f64_status lsx_dsd_f64_spool_rewind(lsx_dsd_f64_spool *);
pcm_f64_progress lsx_dsd_f64_spool_read(lsx_dsd_f64_spool *,double *,size_t);
pcm_f64_status lsx_dsd_f64_spool_close(lsx_dsd_f64_spool *);

/* Phase 06A: bounded, channel-synchronous, direct PCM64 -> composite DSD.
 * The caller owns finite, source-rate interleaved double frames. The output
 * consists solely of interleaved one-bit sign symbols for DSF/DFF writers.
 * No PCM sample traverses sox_sample_t, even transiently. */
typedef struct lsx_pcmdsd lsx_pcmdsd;
#define LSX_DSD_F64_ENCODE_INPUT 256u
#define LSX_DSD_F64_ENCODE_OUTPUT 512u
typedef struct {
  lsx_pcmdsd *channel[64];
  int frontend_selected; /* immutable after first accepted startup */
  struct lsx_dsd_f64_fast_batch *fast_batch;
  uint64_t batch_calls,batch_worker_steps,batch_accepted_steps,batch_handbacks;
  size_t batch_peak_checkpoint_bytes;
  struct lsx_dsd_f64_predictive *predictive;
  uint64_t predictive_steps,predictive_refusals,predictive_restores;
  size_t predictive_peak_checkpoint_bytes;
  double *planar;
  lsx_rate_pair *edge_planar;
  sox_sample_t *bits;
  uint32_t source_hz, native_hz;
  unsigned channels;
  uint64_t source_frames, encoded_frames;
  /* Private runner-owned source generation. The encoder owns the retained
   * planar copy, never a pointer into the caller's storage. Zero owned_frames
   * means no live block. A generation is its first absolute source frame. */
  uint64_t owned_generation;
  size_t owned_frames, owned_at;
  bool finishing, done, peak_only;
  sox_dsd_status_t error;
} lsx_dsd_f64_encoder;

sox_dsd_status_t lsx_dsd_f64_encode_init(lsx_dsd_f64_encoder *encoder,
    uint32_t source_hz, uint32_t native_hz, unsigned channels,
    double reference_scale, double attenuation, bool warn_and_clip);
sox_dsd_status_t lsx_dsd_f64_encode_init_selected(lsx_dsd_f64_encoder *,
    uint32_t source_hz,uint32_t native_hz,unsigned channels,
    double reference_scale,double attenuation,bool warn_and_clip,
    const char *profile_id,unsigned workers);
sox_dsd_status_t lsx_dsd_f64_encode_init_selected_pair(lsx_dsd_f64_encoder *,
    uint32_t,uint32_t,unsigned,double,double,bool,const char *,unsigned);
sox_dsd_status_t lsx_dsd_f64_encode_process(lsx_dsd_f64_encoder *encoder,
    const double *interleaved_pcm, size_t *input_frames,
    sox_sample_t *interleaved_dsd, size_t *output_frames);
/* Private owned source block: the runner retains exactly one immutable
 * nonempty original offered group (<=256 frames) until every frame is used.
 * generation is source_frames at the start of that group, not a pointer.
 * offset and *input_frames describe its entire unconsumed suffix. On every
 * call, including zero-consumption drains, the usual FP and count checks
 * run before using the retained planar words. Borrowed calls always validate
 * afresh and retire any cached view. This is not a public libSoX ABI. */
sox_dsd_status_t lsx_dsd_f64_encode_process_owned(lsx_dsd_f64_encoder *,
    const double *, size_t *, uint64_t generation, size_t offset,
    sox_sample_t *, size_t *);
/* Experimental W6A direct stereo packed batch. Only the original logical
 * call is publishable. Callback owns the sink, does not inspect live cores
 * or retain the descriptor, and stops on any writer/cancellation refusal. */
typedef enum {LSX_DSD_BATCH_DECLINED,LSX_DSD_BATCH_PROGRESS,
  LSX_DSD_BATCH_DSP_ERROR,LSX_DSD_BATCH_STOP} lsx_dsd_f64_batch_result;
typedef bool (*lsx_dsd_f64_batch_publish)(void *,const sox_dsd_packed_block_t *,size_t,size_t);
/* Common experimental selector: 0 serial, 1 fast batch, 2 predictive step. */
int lsx_dsd_f64_enable_frontend(lsx_dsd_f64_encoder *);
int lsx_dsd_f64_enable_fast_batch(lsx_dsd_f64_encoder *);
lsx_dsd_f64_batch_result lsx_dsd_f64_encode_batch(lsx_dsd_f64_encoder *,
    const double *,size_t *,uint64_t generation,size_t offset,
    lsx_dsd_f64_batch_publish,void *,sox_dsd_status_t *);
sox_dsd_status_t lsx_dsd_f64_encode_finish(lsx_dsd_f64_encoder *encoder,
    sox_sample_t *interleaved_dsd, size_t *output_frames);
/* Optional private packed result, borrowed until the next encoder call.
 * Non-success never exposes a descriptor, including late EOF count failure
 * with a nonzero internal output count. The caller checks status first. */
int lsx_dsd_f64_encode_packed_supported(const lsx_dsd_f64_encoder *);
sox_dsd_status_t lsx_dsd_f64_encode_process_owned_packed(lsx_dsd_f64_encoder *,
    const double *,size_t *,uint64_t,size_t,sox_dsd_packed_block_t *,size_t *);
sox_dsd_status_t lsx_dsd_f64_encode_finish_packed(lsx_dsd_f64_encoder *,
    sox_dsd_packed_block_t *,size_t *);
/* Run the identical frontend without one-bit generation, including EOF. */
sox_dsd_status_t lsx_dsd_f64_encode_scan_begin(lsx_dsd_f64_encoder *);
sox_dsd_status_t lsx_dsd_f64_encode_scan_peak(const lsx_dsd_f64_encoder *,double *);
/* AUTO headroom gain for a measured peak, against the clip ceiling of the
 * rate's default profile, or of the profile the encoder runs. */
sox_dsd_status_t lsx_dsd_f64_headroom_gain(double,uint32_t,double *);
sox_dsd_status_t lsx_dsd_f64_encode_headroom_gain(const lsx_dsd_f64_encoder *,
    double,double *);
const lsx_pcmdsd *lsx_dsd_f64_encode_channel(const lsx_dsd_f64_encoder *,
    unsigned channel);
/* Test-only admission instrumentation, never enabled in normal encoding. */
typedef void (*lsx_dsd_f64_admission_observer)(void *opaque,
    const double *words, size_t frames);
void lsx_dsd_f64_encode_observe_admitted(lsx_dsd_f64_encoder *,
    unsigned channel, lsx_dsd_f64_admission_observer, void *opaque);
int lsx_dsd_f64_enable_predictive(lsx_dsd_f64_encoder *);
void lsx_dsd_f64_encode_destroy(lsx_dsd_f64_encoder *encoder);

/* Phase 06B: one qualified decoder, bounded PCM64 staging FIFO, ordered
 * operations and one qualified encoder. FIFO capacity is an implementation
 * frame budget (1..256), not a native DSD-bit count. Input and output counts
 * are independently tracked by the unchanged public DSP adapters. */
#define LSX_DSD_F64_TRANSCODE_FIFO_MAX LSX_DSD_F64_ENCODE_INPUT
typedef struct {
  lsx_dsd_f64_decode decoder,reference_decoder;
  lsx_dsd_f64_stream pcm,reference_pcm;
  lsx_dsd_f64_encoder encoder;
  double *decoded, *fifo;
  double *reference_decoded,*reference_fifo,*edge_words;
  size_t fifo_capacity, fifo_at, fifo_frames;
  uint64_t fifo_generation; /* source position at immutable FIFO admission */
  /* Optional read-only test observation at the exact PCM64 encoder input.
   * Normal CLI conversions leave the callback NULL and incur no I/O. */
  void (*pcm_observer)(void *, const double *, size_t, unsigned);
  void *pcm_observer_opaque;
  lsx_dsd_f64_spool *spool; /* capture only after all PCM transformations */
  double adapter_volume, decoder_peak;
  uint64_t decoder_nominal_clips;
  sox_dsd_status_t error;
  bool clip_error, finishing, decoder_done, pcm_done, done;
} lsx_dsd_f64_transcode;

int lsx_dsd_f64_transcode_pair_supported(uint32_t,sox_dsd_decode_profile_t,uint32_t,uint32_t,const char *);
sox_dsd_status_t lsx_dsd_f64_transcode_init(lsx_dsd_f64_transcode *,
    const sox_dsd_decode_options_t *decoder_options,
    bool native_length_known, uint64_t input_native_frames,
    const double *ordered_gains, size_t gain_count,
    const unsigned *output_to_input_map, uint32_t output_native_hz,
    double encoder_reference_scale, double encoder_attenuation,
    bool warn_and_clip, bool adapter_clip_error, size_t fifo_capacity);
sox_dsd_status_t lsx_dsd_f64_transcode_init_selected(lsx_dsd_f64_transcode *,
    const sox_dsd_decode_options_t *,bool,uint64_t,const double *,size_t,
    const unsigned *,uint32_t,double,double,bool,bool,size_t,const char *,unsigned);
/* The native source is either expanded interleaved signs or a packed block;
 * packed_start indexes the first native-bit frame of the packed block. A
 * zero-frame call is not EOF. Returned counts are frames, not scalar words. */
sox_dsd_status_t lsx_dsd_f64_transcode_process(lsx_dsd_f64_transcode *,
    const sox_sample_t *expanded, const sox_dsd_packed_block_t *packed,
    size_t packed_start, size_t *native_frames,
    sox_sample_t *interleaved_bits, size_t *bit_frames);
void lsx_dsd_f64_transcode_capture(lsx_dsd_f64_transcode *,lsx_dsd_f64_spool *);
void lsx_dsd_f64_transcode_observe_pcm(lsx_dsd_f64_transcode *,
    void (*observer)(void *, const double *, size_t, unsigned), void *opaque);
sox_dsd_status_t lsx_dsd_f64_transcode_finish(lsx_dsd_f64_transcode *,
    sox_sample_t *interleaved_bits, size_t *bit_frames);
void lsx_dsd_f64_transcode_destroy(lsx_dsd_f64_transcode *);
#endif
