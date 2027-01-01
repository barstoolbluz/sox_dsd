/* P07 public binary64 reconstruction: one P06 front-end and independent
 * private SRC contexts per channel.  Every channel owns its FIFO/histories;
 * only immutable coefficients are shared.  The intermediate timebase is
 * finite ceil(N/D); the final output uses native N (not rounded R twice).
 *
 * Edge continuation of the intermediate sequence (non-identity SRC only):
 * the private SRC extends its finite input with numeric zero, which leaks
 * the intermediate's out-of-band modulator noise near both ends (strongest
 * for the wideband profile). The reconstruction therefore emits P extra
 * intermediate frames before the first and P after the last centered frame
 * (lsx_dsd_reconstruction_set_edge_frames), decoded from the same native
 * edge continuation that fills its own filter support. No prediction runs on
 * the decoded intermediate: its rounding differs between FIR kernel tiers,
 * and a prediction from it would magnify that difference. P covers the SRC
 * support (about 10 / transition width) in whole output frames; the P * out
 * / in outputs that belong to the leading frames are dropped. Every channel
 * receives them (at an idle-cycle edge they are the decoded idle cycle), so
 * all channels' SRCs see the same input counts and run in lock step; the
 * legacy dsdpcm path, with one decoder per channel, requires that.
 */
#include "sox_i.h"
#include "dsd_decode.h"
#include "dsd_packed.h"
#include "rate_internal.h"
#include "dsd.h"
#include <inttypes.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define DSD_QUEUE 64
#define MID_BLOCK 128 /* intermediate frames per SRC call in the stream */
#define MID_WIDE 2048 /* and per call of the reconstruction, if memory allows */
#define MID_STRAIGHT 1024 /* and per SRC call without the queue */
#define OUT_STRAIGHT 512
struct sox_dsd_decoder {
  sox_dsd_decode_options_t cfg;
  lsx_dsd_reconstruction *front;
  lsx_rate_f64_t **src;
  double *queue, *intermediate, *tmp; /* queue: [c * qcap + i]; tmp: qcap */
  size_t mid_pos, mid_n; /* intermediate frames the SRCs have not taken yet */
  size_t mid_cap;        /* frames in intermediate */
  const double *ahead;   /* see lsx_dsd_decoder_ahead */
  size_t ahead_from, ahead_to;
  size_t qcap;
  unsigned *qhead, *qlen; /* per channel: channels may run a few frames apart */
  unsigned front_done, src_done, finishing, done;
  uint64_t native_frames, intermediate_frames, delivered, target;
  uint64_t reported_native, reported_pcm;
  int reported;                        /* give these two in the report */
  uint64_t native_limit; /* same finite-tail reserve as the reconstruction */
  uint32_t intermediate_hz;
  double pass_hz, gain;
  sox_dsd_status_t error;
  /* Intermediate edge continuation; edge2 == 0 for an identity SRC. */
  unsigned edge2;
  uint64_t pre_frames, trim_frames, mid_seen, real_mid;
  uint64_t *trim; /* per channel: outputs still to drop (same for all) */
  /* Zero-spill pairing (OI-W2-02). A second reconstruction on the pristine
   * numeric-zero boundary runs in lock step with the continued one; the SRC
   * carries (reference, continued) words, so a continued output differs from
   * the reference only within the literal FIR reach of a differing input.
   * Always on for a non-identity SRC; on request (pair outputs) otherwise. */
  lsx_dsd_reconstruction *front_ref;
  double *intermediate_ref, *queue_ref;
  lsx_rate_pair *ptmp;
  unsigned paired, output_reference;
  /* Edge-only reference: parked once both reconstructions hold the same
   * filter state (the reference words then equal the continued words);
   * restored from the continued state when finish starts. */
  unsigned ref_parked;
  uint64_t parked_at;
  unsigned group_channels; /* nonzero: see lsx_dsd_decoder_set_member */
};

/* The original initializer is an existing ABI entry point. It cannot know
 * whether the caller allocated the P07 version-1 prefix or P11's extension:
 * do NOT clear/write past the original size. The extended initializer is
 * explicit so an existing binary never receives a larger write. */
static void init_options_defaults(sox_dsd_decode_options_t *options)
{
  options->version = 1;
  /* Unified standard decoder: former v1 mastering coefficient bank. */
  options->profile = SOX_DSD_DECODE_MASTERING;
  options->level = SOX_DSD_LEVEL_PRESERVE;
  options->bandwidth = SOX_DSD_BANDWIDTH_ADAPT;
}

void sox_dsd_decode_options_init(sox_dsd_decode_options_t *options)
{
  if (!options) return;
  memset(options, 0, offsetof(sox_dsd_decode_options_t,kernel_fir));
  options->size = offsetof(sox_dsd_decode_options_t,kernel_fir);
  init_options_defaults(options);
}

void sox_dsd_decode_options_init_extended(sox_dsd_decode_options_t *options)
{
  if (!options) return;
  memset(options, 0, sizeof(*options));
  options->size = sizeof(*options);
  init_options_defaults(options);
}

const char *lsx_dsd_decoder_kernel_name(const sox_dsd_decoder_t *ctx)
{
  return ctx ? lsx_dsd_reconstruction_kernel_name(ctx->front) : NULL;
}

sox_dsd_status_t lsx_dsd_decoder_reference_boundary(sox_dsd_decoder_t *ctx)
{
  if (!ctx || ctx->native_frames || ctx->finishing || ctx->done || ctx->error)
    return SOX_DSD_BAD_ARGUMENT;
  /* A paired decoder already runs the reference: deliver its words. */
  if (ctx->paired) {ctx->output_reference=1;return SOX_DSD_OK;}
  if (ctx->edge2 || ctx->cfg.output_hz!=ctx->intermediate_hz)
    return SOX_DSD_UNSUPPORTED;
  return lsx_dsd_reconstruction_reference_boundary(ctx->front);
}

void lsx_dsd_decoder_set_member(sox_dsd_decoder_t *ctx, unsigned channels)
{
  ctx->group_channels = channels;
}

int lsx_dsd_decoder_parked(const sox_dsd_decoder_t *ctx, uint64_t *native_frame)
{
  *native_frame = ctx->parked_at;
  return ctx->ref_parked != 0;
}

/* Single-channel decoders: the reconstruction outputs of the packed block
 * given next are at out, as far as its frames from .. to - 1 complete them. */
void lsx_dsd_decoder_ahead(sox_dsd_decoder_t *ctx, const double *out, size_t from, size_t to)
{
  ctx->ahead = out;
  ctx->ahead_from = from;
  ctx->ahead_to = to;
}

lsx_dsd_reconstruction *lsx_dsd_decoder_front(sox_dsd_decoder_t *ctx)
{
  return ctx->front;
}

int lsx_dsd_decoder_paired(const sox_dsd_decoder_t *ctx)
{
  return ctx && ctx->paired;
}

void sox_dsd_decoder_destroy(sox_dsd_decoder_t *ctx)
{
  unsigned c;
  if (!ctx) return;
  if (ctx->src)
    for (c = 0; c < ctx->cfg.channels; ++c)
      lsx_rate_f64_destroy(ctx->src[c]);
  lsx_dsd_reconstruction_destroy(ctx->front);
  lsx_dsd_reconstruction_destroy(ctx->front_ref);
  lsx_dsd_free(ctx->intermediate_ref);
  lsx_dsd_free(ctx->queue_ref);
  lsx_dsd_free(ctx->ptmp);
  lsx_dsd_free(ctx->src);
  lsx_dsd_free(ctx->queue);
  lsx_dsd_free(ctx->tmp);
  lsx_dsd_free(ctx->qhead);
  lsx_dsd_free(ctx->qlen);
  lsx_dsd_free(ctx->trim);
  lsx_dsd_free(ctx->intermediate);
  lsx_dsd_free(ctx);
}

static sox_dsd_status_t decoder_create(
    const sox_dsd_decode_options_t *options, sox_dsd_decoder_t **out,
    unsigned want_pair)
{
  sox_dsd_decoder_t *ctx;
  sox_dsd_decode_options_t resolved;
  const lsx_dsd_frontend_profile *profile;
  lsx_rate_f64_config rc;
  sox_dsd_status_t st;
  unsigned c;
  if (!out) return SOX_DSD_BAD_ARGUMENT;
  *out = NULL;
  /* Version 1 accepts its original record prefix without reading beyond the
   * caller's advertised size. New fields default to NULL/automatic. */
  if (!options || options->size < offsetof(sox_dsd_decode_options_t,kernel_fir) ||
      (options->size > offsetof(sox_dsd_decode_options_t,kernel_fir) &&
       options->size < offsetof(sox_dsd_decode_options_t,kernel_fir) +
           sizeof(options->kernel_fir)) ||
      options->version != 1) return SOX_DSD_BAD_ARGUMENT;
  sox_dsd_decode_options_init_extended(&resolved);
  memcpy(&resolved,options,options->size < sizeof(resolved) ?
      options->size : sizeof(resolved));
  resolved.size = sizeof(resolved);
  if (!resolved.channels || resolved.channels > LSX_DSD_RECONSTRUCTION_MAX_CHANNELS ||
      !lsx_dsd_pcm_rate_supported(resolved.output_hz) ||
      (resolved.profile != SOX_DSD_DECODE_MASTERING &&
       resolved.profile != SOX_DSD_DECODE_WIDEBAND) ||
      resolved.level > SOX_DSD_LEVEL_SACD ||
      resolved.bandwidth > SOX_DSD_BANDWIDTH_STRICT)
    return SOX_DSD_BAD_ARGUMENT;
  profile = lsx_dsd_frontend_profile_find(resolved.native_hz,
      (lsx_dsd_decode)resolved.profile);
  if (!profile) return SOX_DSD_UNSUPPORTED;
  if (resolved.bandwidth == SOX_DSD_BANDWIDTH_STRICT &&
      profile->intermediate_hz != resolved.output_hz &&
      .475 * fmin((double)profile->intermediate_hz,
                  (double)resolved.output_hz) + 1e-9 < profile->pass_hz)
    return SOX_DSD_UNSUPPORTED;
  ctx = lsx_dsd_calloc(1, sizeof(*ctx));
  if (!ctx) return SOX_DSD_NUMERIC_ERROR;
  ctx->cfg = resolved;
  ctx->intermediate_hz = profile->intermediate_hz;
  ctx->pass_hz = lsx_dsd_effective_bandwidth(profile->pass_hz,
      profile->intermediate_hz, resolved.output_hz);
  ctx->gain = resolved.level == SOX_DSD_LEVEL_SACD ? 2. : 1.;
  ctx->src = lsx_dsd_calloc(resolved.channels, sizeof(*ctx->src));
  ctx->intermediate = lsx_dsd_calloc((size_t)resolved.channels * MID_BLOCK, sizeof(double));
  ctx->qhead = lsx_dsd_calloc(resolved.channels, sizeof(unsigned));
  ctx->qlen = lsx_dsd_calloc(resolved.channels, sizeof(unsigned));
  ctx->trim = lsx_dsd_calloc(resolved.channels, sizeof(uint64_t));
  if (!ctx->src || !ctx->intermediate || !ctx->qhead || !ctx->qlen || !ctx->trim)
    goto fail;
  st=lsx_dsd_reconstruction_create_kernel(resolved.native_hz,
      (lsx_dsd_decode)resolved.profile, resolved.channels,
      resolved.kernel_fir,&ctx->front);
  if (st!=SOX_DSD_OK) {
    sox_dsd_decoder_destroy(ctx);
    return st; /* Preserve UNSUPPORTED, do not disguise it as NUMERIC_ERROR. */
  }
  rc.input_hz = profile->intermediate_hz;
  rc.output_hz = resolved.output_hz;
  rc.bandwidth_0db_pct = 95.;
  rc.rejection_db = 180.;
  rc.phase_percent = 50;
  ctx->paired = want_pair || rc.input_hz != rc.output_hz;
  if (ctx->paired) {
    st=lsx_dsd_reconstruction_create_kernel(resolved.native_hz,
        (lsx_dsd_decode)resolved.profile, resolved.channels,
        resolved.kernel_fir,&ctx->front_ref);
    if (st!=SOX_DSD_OK) {
      sox_dsd_decoder_destroy(ctx);
      return st;
    }
    ctx->intermediate_ref = lsx_dsd_calloc(resolved.channels, sizeof(double));
    if (!ctx->intermediate_ref) goto fail;
  }
  for (c = 0; c < resolved.channels; ++c)
    if ((ctx->paired ? lsx_rate_f64_create_decoder_pair(&rc, &ctx->src[c]) :
         lsx_rate_f64_create(&rc, &ctx->src[c])) != SOX_DSD_OK)
      goto fail;
  if (rc.input_hz != rc.output_hz) {
    /* P >= 400 / min(in, out) seconds of input (10 / transition width; the
     * SRC passes 95 % of the lower Nyquist frequency), rounded up to a whole
     * number of output frames. Measured need at 48 kHz: about 5.8 ms. */
    const uint64_t lo = rc.input_hz < rc.output_hz ? rc.input_hz : rc.output_hz;
    uint64_t a = rc.input_hz, b = rc.output_hz, step, P;
    while (b) { uint64_t t = a % b; a = b; b = t; }
    step = rc.input_hz / a;
    P = (400u * (uint64_t)rc.input_hz + lo - 1) / lo;
    P = (P + step - 1) / step * step;
    for (c = 0; c < resolved.channels; ++c) {
      st = lsx_rate_f64_align_decode_prefix(ctx->src[c], P);
      if (st != SOX_DSD_OK) {
        sox_dsd_decoder_destroy(ctx);
        return st;
      }
    }
    st = lsx_dsd_reconstruction_set_edge_frames(ctx->front, P, P);
    if (st == SOX_DSD_OK)
      st = lsx_dsd_reconstruction_set_edge_frames(ctx->front_ref, P, P);
    if (st != SOX_DSD_OK) {
      sox_dsd_decoder_destroy(ctx);
      return st;
    }
    ctx->edge2 = 1;
    ctx->pre_frames = P;
    ctx->trim_frames = P / step * (rc.output_hz / a);
    for (c = 0; c < resolved.channels; ++c) ctx->trim[c] = ctx->trim_frames;
  }
  if (ctx->paired) {
    st = lsx_dsd_reconstruction_reference_boundary(ctx->front_ref);
    if (st != SOX_DSD_OK) {
      sox_dsd_decoder_destroy(ctx);
      return st;
    }
  }
  ctx->native_limit = lsx_dsd_reconstruction_real_frame_limit(ctx->front);
  ctx->qcap = DSD_QUEUE;
  ctx->queue = lsx_dsd_calloc((size_t)resolved.channels * ctx->qcap, sizeof(double));
  ctx->tmp = lsx_dsd_calloc(ctx->qcap, sizeof(double));
  if (!ctx->queue || !ctx->tmp) goto fail;
  if (ctx->paired) {
    ctx->queue_ref = lsx_dsd_calloc((size_t)resolved.channels * ctx->qcap, sizeof(double));
    ctx->ptmp = lsx_dsd_calloc(ctx->qcap, sizeof(lsx_rate_pair));
    if (!ctx->queue_ref || !ctx->ptmp) goto fail;
  }
  *out = ctx;
  return SOX_DSD_OK;
fail:
  sox_dsd_decoder_destroy(ctx);
  return SOX_DSD_NUMERIC_ERROR;
}

sox_dsd_status_t sox_dsd_decoder_create(
    const sox_dsd_decode_options_t *options, sox_dsd_decoder_t **out)
{
  return decoder_create(options, out, 0);
}

sox_dsd_status_t lsx_dsd_decoder_create_paired(
    const sox_dsd_decode_options_t *options, sox_dsd_decoder_t **out)
{
  return decoder_create(options, out, 1);
}

static unsigned qmin(const sox_dsd_decoder_t *ctx)
{
  unsigned c, m = ctx->qlen[0];
  for (c = 1; c < ctx->cfg.channels; ++c) if (ctx->qlen[c] < m) m = ctx->qlen[c];
  return m;
}

/* Queue SRC outputs of channel c, dropping the first trim (the outputs that
 * belong to the leading frames). Every channel drops the same count. */
static sox_dsd_status_t enqueue(sox_dsd_decoder_t *ctx, unsigned c,
                                const double *tmp, size_t produced)
{
  const size_t drop = ctx->trim[c] < produced ? (size_t)ctx->trim[c] : produced;
  size_t j;
  if (produced - drop > ctx->qcap - ctx->qlen[c])
    return ctx->error = SOX_DSD_NUMERIC_ERROR;
  for (j = drop; j < produced; ++j) {
    const size_t at = (size_t)c * ctx->qcap +
        (ctx->qhead[c] + ctx->qlen[c] + j - drop) % ctx->qcap;
    if (ctx->paired) {
      ctx->queue_ref[at] = ctx->ptmp[j].reference;
      ctx->queue[at] = ctx->ptmp[j].continued;
    } else ctx->queue[at] = tmp[j];
  }
  ctx->trim[c] -= drop;
  ctx->qlen[c] += (unsigned)(produced - drop);
  return SOX_DSD_OK;
}

/* Push one intermediate value to channel c's private SRC. Each frame can
 * produce at most eight PCM frames at the admitted output clocks. */
static sox_dsd_status_t push_one(sox_dsd_decoder_t *ctx, unsigned c, double x, int real)
{
  size_t consumed = 1, produced = ctx->qcap - ctx->qlen[c];
  sox_dsd_status_t st;
  if (ctx->paired) {
    const lsx_rate_pair w = {ctx->ref_parked && real ? x : ctx->intermediate_ref[c], x};
    st = lsx_rate_f64_process_pair(ctx->src[c], &w, &consumed, ctx->ptmp, &produced);
  } else
    st = lsx_rate_f64_process(ctx->src[c], &x, &consumed, ctx->tmp, &produced);
  if ((st != SOX_DSD_NEED_INPUT && st != SOX_DSD_NEED_OUTPUT) || consumed != 1)
    return ctx->error = SOX_DSD_NUMERIC_ERROR;
  return enqueue(ctx, c, ctx->tmp, produced);
}

/* Push the frame in ctx->intermediate to every channel. */
static sox_dsd_status_t push_mid(sox_dsd_decoder_t *ctx, int real)
{
  unsigned c;
  for (c = 0; c < ctx->cfg.channels; ++c)
    if (push_one(ctx, c, ctx->intermediate[c], real) != SOX_DSD_OK) return ctx->error;
  if (real) ++ctx->intermediate_frames;
  return SOX_DSD_OK;
}

/* Give the pending block of real frames to the SRCs, as far as the queues
 * have room for the output. Used while the reference is parked, so both
 * words of a pair are the continued one. */
static sox_dsd_status_t push_block(sox_dsd_decoder_t *ctx)
{
  const unsigned channels = ctx->cfg.channels;
  const size_t n = min(ctx->mid_n - ctx->mid_pos, MID_BLOCK);
  const double *x = ctx->intermediate + ctx->mid_pos * channels;
  size_t used = 0, progress = 0, i;
  unsigned c;
  for (c = 0; c < channels; ++c) {
    size_t consumed = n, produced = ctx->qcap - ctx->qlen[c];
    sox_dsd_status_t st;
    if (ctx->paired) {
      lsx_rate_pair w[MID_BLOCK];
      for (i = 0; i < n; ++i) w[i].reference = w[i].continued = x[i * channels + c];
      st = lsx_rate_f64_process_pair(ctx->src[c], w, &consumed, ctx->ptmp, &produced);
    } else {
      double w[MID_BLOCK];
      for (i = 0; i < n; ++i) w[i] = x[i * channels + c];
      st = lsx_rate_f64_process(ctx->src[c], w, &consumed, ctx->tmp, &produced);
    }
    if ((st != SOX_DSD_NEED_INPUT && st != SOX_DSD_NEED_OUTPUT) || (c && consumed != used))
      return ctx->error = SOX_DSD_NUMERIC_ERROR;
    used = consumed;
    progress |= consumed | produced;
    if (enqueue(ctx, c, ctx->tmp, produced) != SOX_DSD_OK) return ctx->error;
  }
  if (!progress) return ctx->error = SOX_DSD_NUMERIC_ERROR;
  ctx->mid_pos += used;
  if (ctx->mid_pos == ctx->mid_n) ctx->mid_pos = ctx->mid_n = 0;
  return SOX_DSD_OK;
}

/* The same for a single channel whose queue is empty, straight to the
 * caller's output; room is not 0. */
static sox_dsd_status_t push_straight(sox_dsd_decoder_t *ctx, double *output, double *output_ref,
    size_t room, size_t *made)
{
  size_t n = 0, i, k = 0;
  const double *x = ctx->intermediate + ctx->mid_pos;
  const uint64_t left = ctx->target - ctx->delivered;
  size_t produced = min(room, OUT_STRAIGHT);
  sox_dsd_status_t st;
  if (produced > left) produced = (size_t)left;
  /* First what the SRC still has of earlier input: a block can give more than
   * one call takes, and what stays behind would grow with the stream. */
  if (!lsx_rate_f64_waiting(ctx->src[0])) n = min(ctx->mid_n - ctx->mid_pos, MID_STRAIGHT);
  if (ctx->paired) {
    lsx_rate_pair w[MID_STRAIGHT], y[OUT_STRAIGHT];
    for (i = 0; i < n; ++i) w[i].reference = w[i].continued = x[i];
    st = lsx_rate_f64_process_pair(ctx->src[0], w, &n, y, &produced);
    for (; k < produced && ctx->trim[0]; ++k) --ctx->trim[0];
    for (i = k; i < produced; ++i)
      output[i - k] = ctx->gain * (ctx->output_reference ? y[i].reference : y[i].continued);
    if (output_ref) for (i = k; i < produced; ++i) output_ref[i - k] = ctx->gain * y[i].reference;
  } else {
    st = lsx_rate_f64_process(ctx->src[0], x, &n, output, &produced);
    if (ctx->trim[0]) return ctx->error = SOX_DSD_NUMERIC_ERROR; /* paired only */
    for (i = 0; i < produced; ++i) output[i] = ctx->gain * output[i];
  }
  if ((st != SOX_DSD_NEED_INPUT && st != SOX_DSD_NEED_OUTPUT) || (!n && !produced))
    return ctx->error = SOX_DSD_NUMERIC_ERROR;
  *made = produced - k;
  ctx->delivered += produced - k;
  ctx->mid_pos += n;
  if (ctx->mid_pos == ctx->mid_n) ctx->mid_pos = ctx->mid_n = 0;
  return SOX_DSD_OK;
}

/* A new intermediate frame from the reconstruction: one of the P leading
 * frames, a real frame, or, once finishing, one of the P trailing frames.
 * All go to every channel; only real frames are counted. */
static sox_dsd_status_t accept_mid(sox_dsd_decoder_t *ctx)
{
  const uint64_t idx = ctx->mid_seen++;
  const int real = !ctx->edge2 || (idx >= ctx->pre_frames &&
      (!ctx->finishing || idx - ctx->pre_frames < ctx->real_mid));
  /* The pre-edge-fix SRC saw numeric zero (its initial history and its
   * finishing padding) where the continuation supplies edge frames. A
   * zero-history decode of those frames is not zero: its lookahead reaches
   * real decisions. The reference word is therefore exactly +0. */
  if (!real && ctx->paired) {
    unsigned c;
    for (c = 0; c < ctx->cfg.channels; ++c) ctx->intermediate_ref[c] = 0.;
  }
  return push_mid(ctx, real);
}

/* Finish, after the reconstruction is done: give channel c (whose queue is
 * empty) more output from its SRC's own flush. */
static sox_dsd_status_t refill(sox_dsd_decoder_t *ctx, unsigned c)
{
  size_t produced = ctx->qcap - ctx->qlen[c];
  sox_dsd_status_t st = ctx->paired ?
      lsx_rate_f64_finish_pair(ctx->src[c], ctx->target + ctx->trim_frames,
          ctx->ptmp, &produced) :
      lsx_rate_f64_finish(ctx->src[c],
      ctx->target + ctx->trim_frames, ctx->tmp, &produced);
  if (st != SOX_DSD_NEED_OUTPUT && st != SOX_DSD_DONE) return ctx->error = st;
  if (!produced) return ctx->error = SOX_DSD_NUMERIC_ERROR;
  return enqueue(ctx, c, ctx->tmp, produced);
}

/* Both callers have already admitted a complete frame. */
static void pop(sox_dsd_decoder_t *ctx, double *output, double *output_ref)
{
  unsigned c;
  for (c = 0; c < ctx->cfg.channels; ++c) {
    const size_t at = (size_t)c * ctx->qcap + ctx->qhead[c];
    output[c] = ctx->gain * (ctx->output_reference ? ctx->queue_ref : ctx->queue)[at];
    if (output_ref) output_ref[c] = ctx->gain * ctx->queue_ref[at];
    if (++ctx->qhead[c] == ctx->qcap) ctx->qhead[c] = 0;
    --ctx->qlen[c];
  }
  ++ctx->delivered;
}

/* Common finite SRC/count pipeline for expanded and packed first stages. */
static sox_dsd_status_t decoder_process(sox_dsd_decoder_t *ctx,
    const sox_sample_t *input, const sox_dsd_packed_block_t *packed,
    size_t start, size_t *input_frames, double *output, double *output_ref,
    size_t *output_frames)
{
  size_t avail, cap, used = 0, made = 0;
  if (!ctx) return SOX_DSD_BAD_ARGUMENT;
  if (!input_frames || !output_frames) return ctx->error = SOX_DSD_BAD_ARGUMENT;
  avail = *input_frames;
  cap = *output_frames;
  *input_frames = *output_frames = 0;
  if (ctx->error) return ctx->error;
  if (ctx->finishing) return ctx->error = SOX_DSD_BAD_ARGUMENT;
  if (!cap) return SOX_DSD_NEED_OUTPUT;
  if ((avail && !input && !packed) || !output ||
      (packed && (!lsx_dsd_packed_validate(packed) ||
         packed->channels != ctx->cfg.channels ||
         start > packed->frames || avail > packed->frames - start)) ||
      (avail > SIZE_MAX / ctx->cfg.channels) ||
      (!packed && avail > SIZE_MAX / sizeof(*input) / ctx->cfg.channels) ||
      cap > SIZE_MAX / sizeof(*output) / ctx->cfg.channels ||
      avail > UINT64_MAX - ctx->native_frames)
    return ctx->error = SOX_DSD_BAD_ARGUMENT;
  while (made < cap) {
    unsigned queued=qmin(ctx);
    if (queued && ctx->delivered < ctx->target) {
      pop(ctx, output + made * ctx->cfg.channels,
          output_ref ? output_ref + made * ctx->cfg.channels : NULL);
      ++made;
      continue;
    }
    if (ctx->mid_n) {
      if (ctx->cfg.channels == 1 && !queued && ctx->delivered < ctx->target) {
        size_t got;
        if (push_straight(ctx, output + made, output_ref ? output_ref + made : NULL,
              cap - made, &got) != SOX_DSD_OK) return ctx->error;
        made += got;
      } else if (push_block(ctx) != SOX_DSD_OK) return ctx->error;
      continue;
    }
    if (used == avail) {
      /* Nothing stays in the SRC that this input can give: how much one call
       * of the SRC makes depends on optional memory, and the decoders of a
       * team's channels need equal counts. */
      if (packed && made < cap && ctx->mid_cap && ctx->cfg.channels == 1 && !queued &&
          ctx->delivered < ctx->target && lsx_rate_f64_waiting(ctx->src[0])) {
        size_t got;
        if (push_straight(ctx, output + made, output_ref ? output_ref + made : NULL,
              cap - made, &got) != SOX_DSD_OK) return ctx->error;
        made += got;
        continue;
      }
      break;
    }
    {
      /* Between the edges, once the reference is parked, all frames are
       * real and one word per channel describes them: work in blocks. */
      const int block = (!ctx->paired || ctx->ref_parked) &&
          (!ctx->edge2 || ctx->mid_seen >= ctx->pre_frames) &&
          ctx->native_frames < ctx->native_limit;
      size_t consumed = 1, produced;
      sox_dsd_status_t st;
      /* With no held PCM, the first new intermediate output is the next
       * possible release event. Let the existing reconstruction consume up
       * to that event, without any new buffering or lookahead. A held frame
       * still advances one native clock at a time. Preserve the old valid
       * prefix at the tail-reserve boundary instead of rejecting the whole
       * offered input span early. At the limit, the one-frame call below
       * triggers the reconstruction's unchanged sticky overflow error. */
      if (block || (!queued && ctx->native_frames < ctx->native_limit)) {
        uint64_t remaining = ctx->native_limit - ctx->native_frames;
        consumed = avail - used;
        if (consumed > remaining) consumed = (size_t)remaining;
      }
      if (block && !ctx->mid_cap) {
        const size_t bytes = (size_t)ctx->cfg.channels * MID_WIDE * sizeof(double);
        /* The caller of the sample form runs one decoder per channel and needs
         * the same counts from each, so its block size cannot depend on a claim. */
        double *wide = packed && lsx_dsd_memory_fits(bytes) ? lsx_dsd_malloc(bytes) : NULL;
        ctx->mid_cap = wide ? MID_WIDE : MID_BLOCK;
        if (ctx->cfg.channels == 1) lsx_rate_f64_batch(ctx->src[0], MID_STRAIGHT);
        if (wide) {
          lsx_dsd_free(ctx->intermediate);
          ctx->intermediate = wide;
        }
      }
      produced = block ? ctx->mid_cap : 1;
      lsx_dsd_reconstruction_ahead(ctx->front, block && packed ? ctx->ahead : NULL,
          ctx->ahead_from, ctx->ahead_to);
      st = packed ? lsx_dsd_reconstruction_process_packed(ctx->front,
          packed, start + used, &consumed, ctx->intermediate, &produced) :
          lsx_dsd_reconstruction_process(ctx->front,
              input + used * ctx->cfg.channels, &consumed,
              ctx->intermediate, &produced);
      if (!ctx->ref_parked && ctx->paired && (st == SOX_DSD_NEED_INPUT || st == SOX_DSD_NEED_OUTPUT)) {
        /* Same native words, same scheduler: the reference must take
         * exactly the same count and reach the same output event. */
        size_t rc = consumed, rp = 1;
        sox_dsd_status_t rs = packed ?
            lsx_dsd_reconstruction_process_packed(ctx->front_ref, packed,
                start + used, &rc, ctx->intermediate_ref, &rp) :
            lsx_dsd_reconstruction_process(ctx->front_ref,
                input + used * ctx->cfg.channels, &rc, ctx->intermediate_ref, &rp);
        if ((rs != SOX_DSD_NEED_INPUT && rs != SOX_DSD_NEED_OUTPUT) ||
            rc != consumed || rp != produced)
          return ctx->error = SOX_DSD_NUMERIC_ERROR;
        if (produced &&
            lsx_dsd_reconstruction_state_equal(ctx->front, ctx->front_ref)) {
          ctx->ref_parked = 1;
          ctx->parked_at = ctx->native_frames;
          if (!ctx->group_channels) lsx_debug("zero-spill reference parked after %" PRIu64 " native frames",
              ctx->native_frames);
        }
      }
      /* Invalid native data can follow an accepted prefix. Account for
       * that prefix exactly as the former one-frame loop did, even though
       * the public error return still exposes zero consumed/produced counts. */
      ctx->native_frames += consumed;
      used += consumed;
      if (!lsx_dsd_count_convert(ctx->native_frames,
           ctx->cfg.native_hz, ctx->cfg.output_hz, &ctx->target))
        return ctx->error = SOX_DSD_NUMERIC_ERROR;
      /* The reconstruction may release held start decisions (replay) without
       * consuming new input; a call must still make progress. */
      if ((st != SOX_DSD_NEED_INPUT && st != SOX_DSD_NEED_OUTPUT) ||
          (!consumed && !produced)) return ctx->error = SOX_DSD_NUMERIC_ERROR;
      if (block) {
        ctx->mid_n = produced;
        ctx->mid_seen += produced;
        ctx->intermediate_frames += produced;
      } else if (produced && accept_mid(ctx) != SOX_DSD_OK)
        return ctx->error;
    }
  }
  *input_frames = used;
  *output_frames = made;
  return used < avail ? SOX_DSD_NEED_OUTPUT : SOX_DSD_NEED_INPUT;
}

sox_dsd_status_t sox_dsd_decoder_process(sox_dsd_decoder_t *ctx,
    const sox_sample_t *input, size_t *input_frames, double *output,
    size_t *output_frames)
{
  return decoder_process(ctx,input,NULL,0,input_frames,output,NULL,output_frames);
}

sox_dsd_status_t sox_dsd_decoder_process_packed(sox_dsd_decoder_t *ctx,
    const sox_dsd_packed_block_t *packed, size_t start_frame,
    size_t *input_frames, double *output, size_t *output_frames)
{
  if (!packed) {
    if (ctx) ctx->error = SOX_DSD_BAD_ARGUMENT;
    return SOX_DSD_BAD_ARGUMENT;
  }
  return decoder_process(ctx,NULL,packed,start_frame,
      input_frames,output,NULL,output_frames);
}

static sox_dsd_status_t decoder_finish(sox_dsd_decoder_t *ctx,
    double *output, double *output_ref, size_t *output_frames)
{
  size_t cap, made = 0;
  if (!ctx) return SOX_DSD_BAD_ARGUMENT;
  if (!output_frames) return ctx->error = SOX_DSD_BAD_ARGUMENT;
  cap = *output_frames;
  *output_frames = 0;
  if (ctx->error) return ctx->error;
  if (ctx->done) return SOX_DSD_DONE;
  if (!cap) return SOX_DSD_NEED_OUTPUT;
  if (!output || cap > SIZE_MAX / sizeof(*output) / ctx->cfg.channels)
    return ctx->error = SOX_DSD_BAD_ARGUMENT;
  if (!ctx->finishing) {
    if (!lsx_dsd_count_convert(ctx->native_frames,
          ctx->cfg.native_hz, ctx->cfg.output_hz, &ctx->target))
      return ctx->error = SOX_DSD_NUMERIC_ERROR;
    ctx->finishing = 1;
    /* Real intermediate frames: ceil(N / D). Later ones are trailing frames. */
    {
      const uint64_t D = ctx->cfg.native_hz / ctx->intermediate_hz;
      ctx->real_mid = ctx->native_frames / D + (ctx->native_frames % D != 0);
    }
  }
  while (made < cap && ctx->delivered < ctx->target) {
    if (qmin(ctx)) {
      pop(ctx, output + made * ctx->cfg.channels,
          output_ref ? output_ref + made * ctx->cfg.channels : NULL);
      ++made;
    } else if (ctx->mid_n) {
      if (push_block(ctx) != SOX_DSD_OK) return ctx->error;
    } else if (!ctx->front_done) {
      size_t produced = 1;
      sox_dsd_status_t st;
      if (ctx->paired && ctx->ref_parked) {
        /* The reference's tail differs (numeric-zero padding): resume it
         * from the continued state, which is the state it would have. */
        if (lsx_dsd_reconstruction_copy_state(ctx->front_ref, ctx->front) != SOX_DSD_OK)
          return ctx->error = SOX_DSD_NUMERIC_ERROR;
        ctx->ref_parked = 0;
      }
      st = lsx_dsd_reconstruction_finish(ctx->front,
          ctx->intermediate, &produced);
      if (ctx->paired && (st == SOX_DSD_DONE || st == SOX_DSD_NEED_OUTPUT)) {
        size_t rp = 1;
        sox_dsd_status_t rs = lsx_dsd_reconstruction_finish(ctx->front_ref,
            ctx->intermediate_ref, &rp);
        if (rs != st || rp != produced) return ctx->error = SOX_DSD_NUMERIC_ERROR;
      }
      if (st == SOX_DSD_DONE) ctx->front_done = 1;
      else if (st != SOX_DSD_NEED_OUTPUT) return ctx->error = st;
      if (produced && accept_mid(ctx) != SOX_DSD_OK) return ctx->error;
    } else {
      unsigned c;
      for (c = 0; c < ctx->cfg.channels; ++c)
        if (!ctx->qlen[c] && refill(ctx, c) != SOX_DSD_OK) return ctx->error;
    }
  }
  *output_frames = made;
  if (ctx->delivered == ctx->target) {
    ctx->done = 1;
    return SOX_DSD_DONE;
  }
  return SOX_DSD_NEED_OUTPUT;
}

sox_dsd_status_t sox_dsd_decoder_finish(sox_dsd_decoder_t *ctx,
    double *output, size_t *output_frames)
{
  return decoder_finish(ctx, output, NULL, output_frames);
}

/* Paired decoder only: also deliver the reference words, frame-aligned. */
sox_dsd_status_t lsx_dsd_decoder_process_ref(sox_dsd_decoder_t *ctx,
    const sox_sample_t *input, size_t *input_frames, double *output,
    double *output_ref, size_t *output_frames)
{
  if (!ctx || !ctx->paired || !output_ref) {
    if (ctx) ctx->error = SOX_DSD_BAD_ARGUMENT;
    return SOX_DSD_BAD_ARGUMENT;
  }
  return decoder_process(ctx,input,NULL,0,input_frames,output,output_ref,output_frames);
}

sox_dsd_status_t lsx_dsd_decoder_process_packed_ref(sox_dsd_decoder_t *ctx,
    const sox_dsd_packed_block_t *packed, size_t start_frame,
    size_t *input_frames, double *output, double *output_ref,
    size_t *output_frames)
{
  if (!ctx || !ctx->paired || !output_ref || !packed) {
    if (ctx) ctx->error = SOX_DSD_BAD_ARGUMENT;
    return SOX_DSD_BAD_ARGUMENT;
  }
  return decoder_process(ctx,NULL,packed,start_frame,input_frames,output,
      output_ref,output_frames);
}

sox_dsd_status_t lsx_dsd_decoder_finish_ref(sox_dsd_decoder_t *ctx,
    double *output, double *output_ref, size_t *output_frames)
{
  if (!ctx || !ctx->paired || !output_ref) {
    if (ctx) ctx->error = SOX_DSD_BAD_ARGUMENT;
    return SOX_DSD_BAD_ARGUMENT;
  }
  return decoder_finish(ctx, output, output_ref, output_frames);
}

void lsx_dsd_decoder_report_at(sox_dsd_decoder_t *ctx, uint64_t native, uint64_t pcm)
{
  ctx->reported = 1;
  ctx->reported_native = native;
  ctx->reported_pcm = pcm;
}

sox_dsd_status_t sox_dsd_decoder_report(const sox_dsd_decoder_t *ctx,
    sox_dsd_report_t *out)
{
  if (!ctx || !out || out->size < sizeof(*out) || out->version != 1)
    return SOX_DSD_BAD_ARGUMENT;
  out->native_frames = ctx->native_frames;
  out->intermediate_frames = ctx->intermediate_frames;
  out->output_frames = ctx->delivered;
  out->native_hz = ctx->cfg.native_hz;
  out->intermediate_hz = ctx->intermediate_hz;
  out->output_hz = ctx->cfg.output_hz;
  out->channels = ctx->group_channels ? ctx->group_channels : ctx->cfg.channels;
  out->applied_gain = ctx->gain;
  out->effective_passband_hz = ctx->pass_hz;
  out->status = ctx->error ? ctx->error : ctx->done ? SOX_DSD_DONE :
                ctx->finishing ? SOX_DSD_NEED_OUTPUT : SOX_DSD_NEED_INPUT;
  if (ctx->reported) {
    out->native_frames = ctx->reported_native;
    out->output_frames = ctx->reported_pcm;
    if (!lsx_dsd_count_convert(ctx->reported_pcm, ctx->cfg.output_hz,
          ctx->intermediate_hz, &out->intermediate_frames)) out->intermediate_frames = 0;
    if (!ctx->error) out->status = SOX_DSD_NEED_INPUT;
  }
  return SOX_DSD_OK;
}
