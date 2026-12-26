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
#include "dsd_decode.h"
#include "dsd_packed.h"
#include "rate_internal.h"
#include "dsd.h"
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define DSD_QUEUE 64
#define DSD_MAX_CHANNELS 64
/* The lut front end is a block engine. Its decoder asks for up to
 * DSD_LUT_MID intermediate frames per reconstruction call and holds up to
 * DSD_LUT_QUEUE PCM frames per channel. DSD_QUEUE remains the bound on one
 * pushed frame's SRC output, as for every per-frame tier. */
#define DSD_LUT_QUEUE 4096
#define DSD_LUT_MID 1024
struct sox_dsd_decoder {
  sox_dsd_decode_options_t cfg;
  lsx_dsd_reconstruction *front;
  lsx_rate_f64_t **src;
  double *queue, *intermediate, *tmp; /* queue: [c * qcap + i]; tmp: qcap */
  unsigned qcap, mid_cap;
  unsigned *qhead, *qlen; /* per channel: channels may run a few frames apart */
  unsigned front_done, src_done, finishing, done;
  uint64_t native_frames, intermediate_frames, delivered, target;
  uint64_t native_limit; /* same finite-tail reserve as the reconstruction */
  uint32_t intermediate_hz;
  double pass_hz, gain;
  sox_dsd_status_t error;
  /* Intermediate edge continuation; edge2 == 0 for an identity SRC. */
  unsigned edge2;
  uint64_t pre_frames, trim_frames, mid_seen, real_mid;
  uint64_t *trim; /* per channel: outputs still to drop (same for all) */
};

/* The original initializer is an existing ABI entry point. It cannot know
 * whether the caller allocated the P07 version-1 prefix or P11's extension:
 * do NOT clear/write past the original size. The extended initializer is
 * explicit so an existing binary never receives a larger write. */
static void init_options_defaults(sox_dsd_decode_options_t *options)
{
  options->version = 1;
  /* Mastering is the sole standard DSD reconstruction profile. */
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

void sox_dsd_decoder_destroy(sox_dsd_decoder_t *ctx)
{
  unsigned c;
  if (!ctx) return;
  if (ctx->src)
    for (c = 0; c < ctx->cfg.channels; ++c)
      lsx_rate_f64_destroy(ctx->src[c]);
  lsx_dsd_reconstruction_destroy(ctx->front);
  free(ctx->src);
  free(ctx->queue);
  free(ctx->tmp);
  free(ctx->qhead);
  free(ctx->qlen);
  free(ctx->trim);
  free(ctx->intermediate);
  free(ctx);
}

sox_dsd_status_t sox_dsd_decoder_create(
    const sox_dsd_decode_options_t *options, sox_dsd_decoder_t **out)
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
      options->version != 1) return SOX_DSD_BAD_ARGUMENT;
  sox_dsd_decode_options_init_extended(&resolved);
  memcpy(&resolved,options,options->size < sizeof(resolved) ?
      options->size : sizeof(resolved));
  resolved.size = sizeof(resolved);
  if (!resolved.channels || resolved.channels > DSD_MAX_CHANNELS ||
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
  ctx = calloc(1, sizeof(*ctx));
  if (!ctx) return SOX_DSD_NUMERIC_ERROR;
  ctx->cfg = resolved;
  ctx->native_limit = UINT64_MAX - profile->delay_native_frames -
      resolved.native_hz / profile->intermediate_hz;
  ctx->intermediate_hz = profile->intermediate_hz;
  ctx->pass_hz = lsx_dsd_effective_bandwidth(profile->pass_hz,
      profile->intermediate_hz, resolved.output_hz);
  ctx->gain = resolved.level == SOX_DSD_LEVEL_SACD ? 2. : 1.;
  ctx->src = calloc(resolved.channels, sizeof(*ctx->src));
  ctx->qhead = calloc(resolved.channels, sizeof(unsigned));
  ctx->qlen = calloc(resolved.channels, sizeof(unsigned));
  ctx->trim = calloc(resolved.channels, sizeof(uint64_t));
  if (!ctx->src || !ctx->qhead || !ctx->qlen || !ctx->trim) goto fail;
  st=lsx_dsd_reconstruction_create_kernel(resolved.native_hz,
      (lsx_dsd_decode)resolved.profile, resolved.channels,
      resolved.kernel_fir,&ctx->front);
  if (st!=SOX_DSD_OK) {
    sox_dsd_decoder_destroy(ctx);
    return st; /* Preserve UNSUPPORTED, do not disguise it as NUMERIC_ERROR. */
  }
  {
    const char *tier = lsx_dsd_reconstruction_kernel_name(ctx->front);
    const int block = tier && !strcmp(tier, "lut");
    ctx->qcap = block ? DSD_LUT_QUEUE : DSD_QUEUE;
    ctx->mid_cap = block ? DSD_LUT_MID : 1;
  }
  ctx->queue = calloc((size_t)resolved.channels * ctx->qcap, sizeof(double));
  ctx->tmp = calloc(ctx->qcap, sizeof(double));
  ctx->intermediate = calloc((size_t)resolved.channels * ctx->mid_cap,
      sizeof(double));
  if (!ctx->queue || !ctx->tmp || !ctx->intermediate) goto fail;
  rc.input_hz = profile->intermediate_hz;
  rc.output_hz = resolved.output_hz;
  rc.bandwidth_0db_pct = 95.;
  rc.rejection_db = 180.;
  rc.phase_percent = 50;
  for (c = 0; c < resolved.channels; ++c)
    if (lsx_rate_f64_create(&rc, &ctx->src[c]) != SOX_DSD_OK)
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
    st = lsx_dsd_reconstruction_set_edge_frames(ctx->front, P, P);
    if (st != SOX_DSD_OK) {
      sox_dsd_decoder_destroy(ctx);
      return st;
    }
    ctx->edge2 = 1;
    ctx->pre_frames = P;
    ctx->trim_frames = P / step * (rc.output_hz / a);
    for (c = 0; c < resolved.channels; ++c) ctx->trim[c] = ctx->trim_frames;
  }
  *out = ctx;
  return SOX_DSD_OK;
fail:
  sox_dsd_decoder_destroy(ctx);
  return SOX_DSD_NUMERIC_ERROR;
}

static unsigned qmin(const sox_dsd_decoder_t *ctx)
{
  unsigned c, m = ctx->qlen[0];
  for (c = 1; c < ctx->cfg.channels; ++c) if (ctx->qlen[c] < m) m = ctx->qlen[c];
  return m;
}

static unsigned qmax(const sox_dsd_decoder_t *ctx)
{
  unsigned c, m = ctx->qlen[0];
  for (c = 1; c < ctx->cfg.channels; ++c) if (ctx->qlen[c] > m) m = ctx->qlen[c];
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
  for (j = drop; j < produced; ++j)
    ctx->queue[(size_t)c * ctx->qcap +
        (ctx->qhead[c] + ctx->qlen[c] + j - drop) % ctx->qcap] = tmp[j];
  ctx->trim[c] -= drop;
  ctx->qlen[c] += (unsigned)(produced - drop);
  return SOX_DSD_OK;
}

/* Push one intermediate value to channel c's private SRC. Each frame can
 * produce at most eight PCM frames at the admitted output clocks, but the
 * SRC may hold more from earlier frames: it releases at most DSD_QUEUE per
 * push, the bound the lut block request relies on. */
static sox_dsd_status_t push_one(sox_dsd_decoder_t *ctx, unsigned c, double x)
{
  size_t consumed = 1, produced = ctx->qcap - ctx->qlen[c];
  sox_dsd_status_t st;
  if (produced > DSD_QUEUE) produced = DSD_QUEUE;
  st = lsx_rate_f64_process(ctx->src[c], &x, &consumed, ctx->tmp, &produced);
  if ((st != SOX_DSD_NEED_INPUT && st != SOX_DSD_NEED_OUTPUT) || consumed != 1)
    return ctx->error = SOX_DSD_NUMERIC_ERROR;
  return enqueue(ctx, c, ctx->tmp, produced);
}

/* Push one intermediate frame to every channel. */
static sox_dsd_status_t push_mid(sox_dsd_decoder_t *ctx, const double *frame,
                                 int real)
{
  unsigned c;
  for (c = 0; c < ctx->cfg.channels; ++c)
    if (push_one(ctx, c, frame[c]) != SOX_DSD_OK) return ctx->error;
  if (real) ++ctx->intermediate_frames;
  return SOX_DSD_OK;
}

/* A new intermediate frame from the reconstruction: one of the P leading
 * frames, a real frame, or, once finishing, one of the P trailing frames.
 * All go to every channel; only real frames are counted. */
static sox_dsd_status_t accept_mid(sox_dsd_decoder_t *ctx, const double *frame)
{
  const uint64_t idx = ctx->mid_seen++;
  return push_mid(ctx, frame, !ctx->edge2 || (idx >= ctx->pre_frames &&
      (!ctx->finishing || idx - ctx->pre_frames < ctx->real_mid)));
}

/* Finish, after the reconstruction is done: give channel c (whose queue is
 * empty) more output from its SRC's own flush. */
static sox_dsd_status_t refill(sox_dsd_decoder_t *ctx, unsigned c)
{
  size_t produced = ctx->qcap - ctx->qlen[c];
  sox_dsd_status_t st;
  if (produced > DSD_QUEUE) produced = DSD_QUEUE;
  st = lsx_rate_f64_finish(ctx->src[c],
      ctx->target + ctx->trim_frames, ctx->tmp, &produced);
  if (st != SOX_DSD_NEED_OUTPUT && st != SOX_DSD_DONE) return ctx->error = st;
  if (!produced) return ctx->error = SOX_DSD_NUMERIC_ERROR;
  return enqueue(ctx, c, ctx->tmp, produced);
}

static int pop(sox_dsd_decoder_t *ctx, double *output)
{
  unsigned c;
  if (!qmin(ctx) || ctx->delivered >= ctx->target) return 0;
  for (c = 0; c < ctx->cfg.channels; ++c) {
    output[c] = ctx->gain * ctx->queue[(size_t)c * ctx->qcap + ctx->qhead[c]];
    ctx->qhead[c] = (unsigned)((ctx->qhead[c] + 1) % ctx->qcap);
    --ctx->qlen[c];
  }
  ++ctx->delivered;
  return 1;
}

/* Common finite SRC/count pipeline for expanded and packed first stages. */
static sox_dsd_status_t decoder_process(sox_dsd_decoder_t *ctx,
    const sox_sample_t *input, const sox_dsd_packed_block_t *packed,
    size_t start, size_t *input_frames, double *output,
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
      (avail && avail > SIZE_MAX / ctx->cfg.channels) ||
      cap > SIZE_MAX / ctx->cfg.channels ||
      avail > UINT64_MAX - ctx->native_frames)
    return ctx->error = SOX_DSD_BAD_ARGUMENT;
  while (made < cap) {
    if (qmin(ctx) && ctx->delivered < ctx->target) {
      pop(ctx, output + made * ctx->cfg.channels);
      ++made;
      continue;
    }
    if (used == avail) break;
    {
      size_t consumed = 1, produced = 1;
      sox_dsd_status_t st;
      /* With no held PCM, the first new intermediate output is the next
       * possible release event. Let the existing reconstruction consume up
       * to that event, without any new buffering or lookahead. A held frame
       * still advances one native clock at a time. Preserve the old valid
       * prefix at the tail-reserve boundary instead of rejecting the whole
       * offered input span early. At the limit, the one-frame call below
       * triggers the reconstruction's unchanged sticky overflow error. */
      if (!qmin(ctx) && ctx->native_frames < ctx->native_limit) {
        uint64_t remaining = ctx->native_limit - ctx->native_frames;
        consumed = avail - used;
        if (consumed > remaining) consumed = (size_t)remaining;
        /* A block front end may complete many intermediate frames now. Ask
         * for no more than the queue can absorb: an identity SRC returns
         * exactly one PCM frame per pushed frame, any other at most
         * DSD_QUEUE. Per-frame tiers keep their single-event request. */
        if (ctx->mid_cap > 1) {
          size_t per = ctx->cfg.output_hz == ctx->intermediate_hz ? 1 : DSD_QUEUE;
          produced = (ctx->qcap - qmax(ctx)) / per;
          if (produced > ctx->mid_cap) produced = ctx->mid_cap;
          if (!produced) produced = 1;
        }
      }
      st = packed ? lsx_dsd_reconstruction_process_packed(ctx->front,
          packed, start + used, &consumed, ctx->intermediate, &produced) :
          lsx_dsd_reconstruction_process(ctx->front,
              input + used * ctx->cfg.channels, &consumed,
              ctx->intermediate, &produced);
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
      {
        size_t i;
        for (i = 0; i < produced; ++i)
          if (accept_mid(ctx, ctx->intermediate + i * ctx->cfg.channels)
              != SOX_DSD_OK)
            return ctx->error;
      }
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
  return decoder_process(ctx,input,NULL,0,input_frames,output,output_frames);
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
      input_frames,output,output_frames);
}

sox_dsd_status_t sox_dsd_decoder_finish(sox_dsd_decoder_t *ctx,
    double *output, size_t *output_frames)
{
  size_t cap, made = 0;
  if (!ctx) return SOX_DSD_BAD_ARGUMENT;
  if (!output_frames) return ctx->error = SOX_DSD_BAD_ARGUMENT;
  cap = *output_frames;
  *output_frames = 0;
  if (ctx->error) return ctx->error;
  if (ctx->done) return SOX_DSD_DONE;
  if (!cap) return SOX_DSD_NEED_OUTPUT;
  if (!output) return ctx->error = SOX_DSD_BAD_ARGUMENT;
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
      pop(ctx, output + made * ctx->cfg.channels);
      ++made;
    } else if (!ctx->front_done) {
      size_t produced = 1;
      sox_dsd_status_t st = lsx_dsd_reconstruction_finish(ctx->front,
          ctx->intermediate, &produced);
      if (st == SOX_DSD_DONE) ctx->front_done = 1;
      else if (st != SOX_DSD_NEED_OUTPUT) return ctx->error = st;
      if (produced && accept_mid(ctx, ctx->intermediate) != SOX_DSD_OK)
        return ctx->error;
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
  out->channels = ctx->cfg.channels;
  out->applied_gain = ctx->gain;
  out->effective_passband_hz = ctx->pass_hz;
  out->status = ctx->error ? ctx->error : ctx->done ? SOX_DSD_DONE :
                ctx->finishing ? SOX_DSD_NEED_OUTPUT : SOX_DSD_NEED_INPUT;
  return SOX_DSD_OK;
}
