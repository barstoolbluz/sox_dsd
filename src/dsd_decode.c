/* P06: bounded scalar cascade of factor-two FIR decimators.
 *
 * Each ring has a mirrored halo: a write to p and p+L makes the L oldest-
 * to-newest samples contiguous at ring+p+1, including wrap.  No block memmove
 * or file-sized allocation is needed.  The native index selected by the stage
 * phases is G mod D; discard G / D causal outputs and the first returned
 * intermediate sample is centered at native time zero.  At EOF, append only
 * filter support to the first stage until ceil(N/D) centered samples exist.
 * A verified balanced eight-bit idle cycle at an endpoint is continued with
 * its exact phase. Any other endpoint is continued by linear prediction from
 * the nearest 50 ms of decisions (at most LSX_DSD_EDGE_MAX_HISTORY; dsd_edge.c);
 * numeric zero remains only when that prediction is unavailable. That history
 * is held at the start, then replayed through the cascade after the start
 * history is primed. On request (lsx_dsd_reconstruction_set_edge_frames), the
 * same continuations also give extra intermediate samples before the first
 * and after the last centered sample, for a following resampler.
 * Rounding mode is inherited.  No modification to the caller FP environment.
 */
#include "sox_i.h"
#include "dsd_decode.h"
#include "dsd_packed.h"
#include "dsd_coeffs.h"
#include "dsd_coeffs_112.h"
#include "dsd_kernels.h"
#include "dsd_edge.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define LSX_DSD_MAX_STAGES 8
#define LSX_DSD_ALIGN 64
#define LSX_DSD_EDGE_BITS 64u

typedef struct {
  const double *h;
  double *ring;
  size_t taps, head;
  uint64_t samples;
  unsigned phase, halfband;
} stage_state;

typedef struct {
  const double *coeff;
  size_t taps;
  int halfband;
} bank;

struct lsx_dsd_reconstruction {
  lsx_dsd_reconstruction_info info;
  const lsx_dsd_kernel *fir; /* selected once, immutable until destroy */
  stage_state *stages; /* stage count x channels, private mutable histories */
  double *histories;   /* single aligned allocation, each ring has a halo */
  void *histories_raw;
  double *frame;       /* per-channel scratch, owned by this context */
  uint64_t real_frames, emitted, raw_outputs, wanted;
  unsigned finish_started, done;
  sox_dsd_status_t error;
  /* Edge continuation. hist: per-channel ring of the last hist_bits native
   * decisions (bit index = native index mod hist_bits), hist_words words per
   * channel. While holding, the first hist_bits decisions are only stored;
   * start_edges() primes the cascade and replay feeds them. */
  uint64_t *hist, *lin;
  uint64_t *acc;       /* per channel: decisions not yet stored, bit k = k-th */
  uint64_t acc_word;   /* ring word that acc belongs to */
  unsigned acc_n;      /* decisions in acc (same for every channel) */
  size_t hist_words;
  uint64_t hist_bits, tail_len, warm_len, replay_pos, replay_end;
  double *tail, *head, *work; /* tail: [c * tail_len + k]; head: warm_len + pre_len */
  /* Extra intermediate samples at the edges (0 unless requested): pre_frames
   * before the first centered sample, post_frames after the last. pre holds
   * the pre_len = pre_frames * D continued decisions per channel that are
   * replayed before the held ones ([c * pre_len + i], oldest first). */
  uint64_t pre_frames, post_frames, pre_len;
  double *pre;
  unsigned holding, replaying, reference_boundary;
  uint64_t edge[];     /* one chronological 64-bit window per channel */
};

static const bank hb = {lsx_dsd_coeff_halfband, 57, 1};
static const bank m64 = {lsx_dsd_coeff_master64_256, 117, 0};
static const bank m128 = {lsx_dsd_coeff_master128, 153, 0};
static const bank m112_256_1024 = {lsx_dsd112_decoder_master256_1024, 229, 0};
static const bank m112_512 = {lsx_dsd112_decoder_master512, 153, 0};
static const bank wide = {lsx_dsd_coeff_wideband, 257, 0};

/* Every individual channel/stage ring begins on a 64-byte boundary. The
 * mirrored halo occupies 2*L elements; only the end padding is unused. */
static size_t ring_stride(size_t taps)
{
  return (2 * taps + 7) & ~(size_t)7;
}

/* Portable C99 64-byte alignment; allocation is freed by its original base. */
static double *allocate_aligned(size_t bytes, void **raw)
{
  uintptr_t start, aligned;
  void *allocation;
  if (bytes > SIZE_MAX - (LSX_DSD_ALIGN - 1)) return NULL;
  allocation = lsx_dsd_calloc(1, bytes + LSX_DSD_ALIGN - 1);
  if (!allocation) return NULL;
  start = (uintptr_t)allocation;
  aligned = (start + LSX_DSD_ALIGN - 1) & ~(uintptr_t)(LSX_DSD_ALIGN - 1);
  *raw = allocation;
  return (double *)aligned;
}

/* Accumulate requested bytes without overflowing any individual allocation
 * or their sum. The limit is SIZE_MAX in production; the same arithmetic
 * can be tested against a smaller address-space extent on a 64-bit host. */
static int add_array_bytes(size_t *total, uint64_t count, size_t lanes,
                           size_t width, size_t limit)
{
  size_t bytes;
  if (!lanes || !width || *total > limit ||
      count > (limit - *total) / width / lanes) return 0;
  bytes = (size_t)count * lanes * width;
  *total += bytes;
  return 1;
}

static int edge_array_bytes(unsigned channels, uint64_t hist_bits,
    uint64_t pre, uint64_t tail, uint64_t head, size_t limit, size_t *total)
{
  uint64_t nout = tail > head ? tail : head;
  size_t work_base;
  if (hist_bits > LSX_DSD_EDGE_MAX_HISTORY) return 0;
  work_base = lsx_dsd_edge_work_doubles((size_t)hist_bits, 0);
  return add_array_bytes(total, pre, channels, sizeof(double), limit) &&
      add_array_bytes(total, tail, channels, sizeof(double), limit) &&
      add_array_bytes(total, head, 1, sizeof(double), limit) &&
      add_array_bytes(total, work_base, 1, sizeof(double), limit) &&
      add_array_bytes(total, nout, 1, sizeof(double), limit);
}

sox_dsd_status_t lsx_dsd_reconstruction_create_kernel(
    uint32_t rate, lsx_dsd_decode profile, unsigned channels,
    const char *kernel_fir, lsx_dsd_reconstruction **out)
{
  lsx_dsd_reconstruction *ctx;
  const bank *last;
  const lsx_dsd_frontend_profile *desc;
  size_t elements = 0, offset = 0, c, ctx_bytes, stage_bytes, frame_bytes, history_bytes, total;
  uint64_t G = 0;
  unsigned depth, j;
  if (!out) return SOX_DSD_BAD_ARGUMENT;
  *out = NULL;
  desc = lsx_dsd_frontend_profile_find(rate,profile);
  if (!channels || channels > LSX_DSD_RECONSTRUCTION_MAX_CHANNELS)
    return SOX_DSD_BAD_ARGUMENT;
  if (!desc) return SOX_DSD_UNSUPPORTED;
  depth = desc->stages;
  if (depth < 1 || depth > LSX_DSD_MAX_STAGES ||
      rate % desc->intermediate_hz) return SOX_DSD_UNSUPPORTED;
  switch (desc->last_bank) {
    case LSX_DSD_BANK_MASTER64_256: last = &m64; break;
    case LSX_DSD_BANK_MASTER128: last = &m128; break;
    case LSX_DSD_BANK_MASTER112_256_1024: last = &m112_256_1024; break;
    case LSX_DSD_BANK_MASTER112_512: last = &m112_512; break;
    case LSX_DSD_BANK_WIDEBAND: last = &wide; break;
    default: return SOX_DSD_UNSUPPORTED;
  }
  ctx_bytes = (size_t)channels * sizeof(uint64_t);
  if (ctx_bytes / sizeof(uint64_t) != channels ||
      ctx_bytes > SIZE_MAX - sizeof(*ctx)) return SOX_DSD_BAD_ARGUMENT;
  ctx_bytes += sizeof(*ctx);
  ctx = lsx_dsd_calloc(1, ctx_bytes);
  if (!ctx) return SOX_DSD_NUMERIC_ERROR; /* allocation failure */
  ctx->info.native_hz = rate;
  ctx->info.intermediate_hz = desc->intermediate_hz;
  ctx->info.factor = rate / desc->intermediate_hz;
  ctx->info.channels = channels;
  ctx->info.stages = depth;
  for (j = 0; j < depth; ++j) {
    const bank *b = (j == depth - 1) ? last : &hb;
    ctx->info.taps[j] = (unsigned)b->taps;
    G += ((uint64_t)(b->taps / 2)) << j;
    if (channels > (SIZE_MAX - elements) / ring_stride(b->taps))
      goto invalid_size;
    elements += (size_t)channels * ring_stride(b->taps);
  }
  if (elements > SIZE_MAX / sizeof(double)) goto invalid_size;
  if (G != desc->delay_native_frames || G < LSX_DSD_EDGE_BITS ||
      ctx->info.factor % 8u) goto invalid_size;
  /* Account for all independently allocated storage without size_t wrap. */
  if (channels > SIZE_MAX / sizeof(stage_state) / depth) goto invalid_size;
  stage_bytes = (size_t)channels * depth * sizeof(stage_state);
  frame_bytes = (size_t)channels * sizeof(double);
  if (frame_bytes / sizeof(double) != channels) goto invalid_size;
  history_bytes = elements * sizeof(double);
  if (history_bytes > SIZE_MAX - (LSX_DSD_ALIGN - 1)) goto invalid_size;
  history_bytes += LSX_DSD_ALIGN - 1;
  if (stage_bytes > SIZE_MAX - ctx_bytes ||
      frame_bytes > SIZE_MAX - ctx_bytes - stage_bytes ||
      history_bytes > SIZE_MAX - ctx_bytes - stage_bytes - frame_bytes)
    goto invalid_size;
  if (lsx_dsd_kernel_select(LSX_DSD_FIR,kernel_fir,&ctx->fir)) goto unsupported_kernel;
  ctx->info.delay_native_frames = G;
  ctx->info.discard_frames = G / ctx->info.factor;
  for (j = 0; j < depth; ++j)
    ctx->info.phases[j] = (unsigned)((G >> j) & 1u);
  ctx->stages = lsx_dsd_calloc((size_t)channels * depth, sizeof(*ctx->stages));
  ctx->frame = lsx_dsd_calloc(channels, sizeof(*ctx->frame));
  ctx->histories = allocate_aligned(elements * sizeof(double), &ctx->histories_raw);
  if (!ctx->stages || !ctx->frame || !ctx->histories) goto no_memory;
  /* Edge continuation storage: 50 ms of decisions per channel (rate is an
   * integer multiple of 8 Hz x D, so rate / 20 is exact for every profile). */
  ctx->hist_bits = (rate / 20u + 63u) / 64u * 64u; /* 50 ms, whole ring words */
  if (ctx->hist_bits > LSX_DSD_EDGE_MAX_HISTORY) ctx->hist_bits = LSX_DSD_EDGE_MAX_HISTORY;
  ctx->hist_words = (size_t)((ctx->hist_bits + 63u) / 64u) + 1u;
  ctx->tail_len = G + 3u * ctx->info.factor + 64u;
  {
    const uint64_t support = 2 * G, D = ctx->info.factor;
    ctx->warm_len = (support / D + (support % D != 0)) * D;
  }
  total = ctx_bytes + stage_bytes + frame_bytes + history_bytes;
  if (!add_array_bytes(&total, ctx->hist_words, (size_t)channels + 1u,
          sizeof(uint64_t), SIZE_MAX) ||
      !add_array_bytes(&total, channels, 1, sizeof(uint64_t), SIZE_MAX) ||
      !edge_array_bytes(channels, ctx->hist_bits, 0, ctx->tail_len,
          ctx->warm_len, SIZE_MAX, &total)) goto invalid_size;
  ctx->hist = lsx_dsd_calloc((size_t)channels * ctx->hist_words, sizeof(uint64_t));
  ctx->lin = lsx_dsd_calloc(ctx->hist_words, sizeof(uint64_t));
  ctx->acc = lsx_dsd_calloc(channels, sizeof(uint64_t));
  ctx->tail = lsx_dsd_calloc((size_t)channels * (size_t)ctx->tail_len, sizeof(double));
  ctx->head = lsx_dsd_calloc((size_t)ctx->warm_len, sizeof(double));
  ctx->work = lsx_dsd_calloc(lsx_dsd_edge_work_doubles((size_t)ctx->hist_bits,
      (size_t)(ctx->tail_len > ctx->warm_len ? ctx->tail_len : ctx->warm_len)),
      sizeof(double));
  if (!ctx->hist || !ctx->lin || !ctx->acc || !ctx->tail ||
      !ctx->head || !ctx->work)
    goto no_memory;
  ctx->holding = 1;
  for (c = 0; c < channels; ++c) {
    for (j = 0; j < depth; ++j) {
      const bank *b = j == depth - 1 ? last : &hb;
      stage_state *st = &ctx->stages[c*depth+j];
      st->h = b->coeff;
      st->taps = b->taps;
      st->ring = ctx->histories + offset;
      st->phase = ctx->info.phases[j];
      st->halfband = (unsigned)b->halfband;
      offset += ring_stride(b->taps);
    }
  }
  ctx->info.allocated_bytes = total;
  *out = ctx;
  return SOX_DSD_OK;
unsupported_kernel:
  lsx_dsd_reconstruction_destroy(ctx);
  return SOX_DSD_UNSUPPORTED;
invalid_size:
  lsx_dsd_reconstruction_destroy(ctx);
  return SOX_DSD_BAD_ARGUMENT;
no_memory:
  lsx_dsd_reconstruction_destroy(ctx);
  return SOX_DSD_NUMERIC_ERROR;
}

sox_dsd_status_t lsx_dsd_reconstruction_create(
    uint32_t rate, lsx_dsd_decode profile, unsigned channels,
    lsx_dsd_reconstruction **out)
{
  return lsx_dsd_reconstruction_create_kernel(rate,profile,channels,NULL,out);
}

sox_dsd_status_t lsx_dsd_reconstruction_set_edge_frames(
    lsx_dsd_reconstruction *ctx, uint64_t pre_frames, uint64_t post_frames)
{
  const uint64_t D = ctx ? ctx->info.factor : 0;
  const uint64_t base_tail = ctx ? ctx->info.delay_native_frames + 3u * D + 64u : 0;
  uint64_t pre_len, tail_len, head_len, nout;
  double *pre = NULL, *tail = NULL, *head = NULL, *work = NULL;
  size_t old_bytes = 0, new_bytes = 0, peak;
  const unsigned ch = ctx ? ctx->info.channels : 0;
  if (!ctx) return SOX_DSD_BAD_ARGUMENT;
  if (ctx->error) return ctx->error;
  if (ctx->real_frames || !ctx->holding || ctx->finish_started || ctx->reference_boundary ||
      pre_frames > (uint64_t)1 << 32 || post_frames > (uint64_t)1 << 32)
    return SOX_DSD_BAD_ARGUMENT;
  pre_len = pre_frames * D;
  tail_len = base_tail + post_frames * D;
  head_len = ctx->warm_len + pre_len;
  nout = tail_len > head_len ? tail_len : head_len;
  /* Replacement storage coexists with the old arrays until every new
   * allocation succeeds. Check both the replacement sum and peak sum. */
  if (!edge_array_bytes(ch, ctx->hist_bits, ctx->pre_len, ctx->tail_len,
          ctx->warm_len + ctx->pre_len, SIZE_MAX, &old_bytes) ||
      old_bytes > ctx->info.allocated_bytes ||
      !edge_array_bytes(ch, ctx->hist_bits, pre_len, tail_len, head_len,
          SIZE_MAX, &new_bytes) ||
      new_bytes > SIZE_MAX - ctx->info.allocated_bytes)
    return SOX_DSD_BAD_ARGUMENT;
  peak = ctx->info.allocated_bytes + new_bytes;
  if (pre_len) pre = lsx_dsd_calloc((size_t)ch * (size_t)pre_len, sizeof(double));
  tail = lsx_dsd_calloc((size_t)ch * (size_t)tail_len, sizeof(double));
  head = lsx_dsd_calloc((size_t)head_len, sizeof(double));
  work = lsx_dsd_calloc(lsx_dsd_edge_work_doubles((size_t)ctx->hist_bits, (size_t)nout),
                sizeof(double));
  if ((pre_len && !pre) || !tail || !head || !work) {
    lsx_dsd_free(pre); lsx_dsd_free(tail); lsx_dsd_free(head); lsx_dsd_free(work);
    return SOX_DSD_NUMERIC_ERROR;
  }
  lsx_dsd_free(ctx->pre); lsx_dsd_free(ctx->tail); lsx_dsd_free(ctx->head); lsx_dsd_free(ctx->work);
  ctx->pre = pre;
  ctx->tail = tail;
  ctx->head = head;
  ctx->work = work;
  ctx->pre_frames = pre_frames;
  ctx->post_frames = post_frames;
  ctx->pre_len = pre_len;
  ctx->tail_len = tail_len;
  ctx->info.allocated_bytes = peak - old_bytes;
  return SOX_DSD_OK;
}

/* Private zero-spill reference: preserve the continuation scheduler but
 * start on pristine numeric-zero histories and use zero at the tail. With
 * extra edge frames (set first), those frames are decoded from numeric
 * zero: the pre-edge-fix SRC saw the same zeros as its initial history and
 * as its finishing padding, on the same aligned DFT grid. */
sox_dsd_status_t lsx_dsd_reconstruction_reference_boundary(lsx_dsd_reconstruction *ctx)
{
  if (!ctx || ctx->real_frames || !ctx->holding || ctx->finish_started ||
      ctx->error)
    return SOX_DSD_BAD_ARGUMENT;
  ctx->reference_boundary=1;
  return SOX_DSD_OK;
}

const char *lsx_dsd_reconstruction_kernel_name(const lsx_dsd_reconstruction *ctx)
{
  return ctx && ctx->fir ? ctx->fir->name : NULL;
}

/* Require eight complete repetitions of a zero-mean byte, irrespective of
 * byte alignment or storage bit order. A nonzero return is a cycle with its
 * oldest bit in bit 7. Incomplete/nonperiodic/unbalanced edges keep the
 * historical numeric-zero boundary condition. */
static unsigned idle_cycle(uint64_t window)
{
  unsigned cycle = (unsigned)(window & 255u), ones = 0, i;
  if (window != UINT64_C(0x0101010101010101) * cycle) return 0;
  for (i = cycle; i; i >>= 1) ones += i & 1u;
  return ones == 4 ? cycle : 0;
}

typedef int (*edge_feed)(lsx_dsd_reconstruction *, unsigned, unsigned,
                         double, double *);

static unsigned hist_bit(const lsx_dsd_reconstruction *ctx, unsigned c,
                         uint64_t index)
{
  const uint64_t pos = index % ctx->hist_bits;
  return (unsigned)(ctx->hist[(size_t)c * ctx->hist_words + (size_t)(pos >> 6)] >>
                    (pos & 63u)) & 1u;
}

/* Store the partial accumulator words. The higher bits of that ring word
 * still hold decisions from one ring length earlier that are inside the
 * window, so they are kept. Every decision accepted so far is then readable. */
static void hist_flush(lsx_dsd_reconstruction *ctx)
{
  const uint64_t keep = ctx->acc_n ? ~((UINT64_C(1) << ctx->acc_n) - 1u) : ~UINT64_C(0);
  unsigned c;
  if (!ctx->acc_n) return;
  for (c = 0; c < ctx->info.channels; ++c) {
    uint64_t *w = &ctx->hist[(size_t)c * ctx->hist_words + (size_t)ctx->acc_word];
    *w = (*w & keep) | ctx->acc[c];
  }
}

/* Append decisions [from, to) of this call (absolute index first + i) to
 * the ring, in order, for every channel: a register accumulator per channel,
 * one store per 64 decisions, no division. */
#define LSX_DSD_HIST_RECORD(BIT_EXPR) do {                                    \
  const uint64_t words_ = ctx->hist_bits >> 6;                               \
  unsigned c_, n_ = ctx->acc_n;                                             \
  uint64_t w_ = ctx->acc_word;                                              \
  for (c_ = 0; c_ < ctx->info.channels; ++c_) {                              \
    uint64_t a_ = ctx->acc[c_];                                             \
    uint64_t *h_ = ctx->hist + (size_t)c_ * ctx->hist_words;                 \
    size_t i_;                                                              \
    n_ = ctx->acc_n; w_ = ctx->acc_word;                                    \
    for (i_ = from; i_ < to; ++i_) {                                        \
      a_ |= (uint64_t)(unsigned)(BIT_EXPR) << n_;                            \
      if (++n_ == 64u) {                                                    \
        h_[w_] = a_; a_ = 0; n_ = 0;                                        \
        if (++w_ == words_) w_ = 0;                                         \
      }                                                                     \
    }                                                                       \
    ctx->acc[c_] = a_;                                                      \
  }                                                                         \
  ctx->acc_n = n_; ctx->acc_word = w_;                                      \
} while (0)

/* Copy native decisions [first, first + n) of channel c, n <= hist_bits, to
 * the linear scratch with a zero guard word (dsd_edge.h layout). */
static void hist_linear(lsx_dsd_reconstruction *ctx, unsigned c,
                        uint64_t first, uint64_t n)
{
  const uint64_t *h = ctx->hist + (size_t)c * ctx->hist_words;
  uint64_t i, pos = n ? first % ctx->hist_bits : 0;
  memset(ctx->lin, 0, ctx->hist_words * sizeof(uint64_t));
  for (i = 0; i < n; ++i) {
    if ((h[pos >> 6] >> (pos & 63u)) & 1u)
      ctx->lin[i >> 6] |= UINT64_C(1) << (i & 63u);
    if (++pos == ctx->hist_bits) pos = 0;
  }
}

/* Start of stream, once real_frames (<= hist_bits) decisions are held and
 * none has entered the cascade. Per channel, fill the complete causal support
 * with history: the recognized idle cycle with its exact phase (unchanged
 * P40B rule, decided on the first 64 decisions), else the backward linear
 * prediction, else numeric zero. The synthetic feed count is a multiple of D
 * and eight; stage counters are then reset (not the filled rings), so all
 * phases, raw output counts and delay compensation keep their clocks. The
 * held decisions are replayed afterwards with ordinary output accounting.
 * For an idle edge this gives the same cascade state and outputs as the
 * former prime-at-64-then-continue sequence. With pre_frames requested, the
 * continuation is pre_len = pre_frames * D decisions longer: the oldest warm
 * ones prime the cascade as above and the newest pre_len ones are replayed,
 * with output accounting, before the held decisions, so pre_frames extra
 * samples (centered at native times -pre_len .. -D) precede the first
 * centered one. A channel without a continuation replays numeric zero. */
static void start_edges(lsx_dsd_reconstruction *ctx, edge_feed feed)
{
  const uint64_t n = ctx->real_frames, warm = ctx->warm_len, P = ctx->pre_len;
  const uint64_t L = warm + P;
  unsigned c, j;
  uint64_t i;
  if (ctx->reference_boundary) {
    /* pre[] was zero-filled by set_edge_frames and is never written here */
    ctx->holding=0;ctx->replaying=1;
    ctx->replay_pos=0;ctx->replay_end=n ? P + n : 0;
    return;
  }
  for (c = 0; c < ctx->info.channels; ++c) {
    stage_state *st = ctx->stages + (size_t)c * ctx->info.stages;
    uint64_t first = 0;
    unsigned cycle = 0;
    int have = 0;
    if (n >= LSX_DSD_EDGE_BITS) {
      for (i = 0; i < LSX_DSD_EDGE_BITS; ++i) first = (first << 1) | hist_bit(ctx, c, i);
      cycle = idle_cycle(first);
      /* The cycle must also cover the filter support (or every held
       * decision, if fewer): modulator output contains short idle-like runs
       * (up to 344 decisions seen at DSD512), and a cut there is not idle. */
      for (i = LSX_DSD_EDGE_BITS; cycle && i < n && i < warm; ++i)
        if (hist_bit(ctx, c, i) != ((cycle >> (7u - (unsigned)(i & 7u))) & 1u)) cycle = 0;
    }
    if (cycle) {
      /* L is a multiple of eight: chronological index i has phase i mod 8 */
      for (i = 0; i < L; ++i)
        ctx->head[L - 1 - i] = (cycle >> (7u - (i & 7u))) & 1u ? 1.0 : -1.0;
      have = 1;
    } else {
      hist_linear(ctx, c, 0, n);
      have = lsx_dsd_edge_predict_bits(ctx->lin, (size_t)n, LSX_DSD_EDGE_START,
                                       ctx->head, (size_t)L, ctx->work);
    }
    if (!have) { /* numeric zero history: rings are still zero */
      if (P) memset(ctx->pre + (size_t)c * P, 0, (size_t)P * sizeof(double));
      continue;
    }
    for (j = 0; j < ctx->info.stages; ++j) {
      memset(st[j].ring, 0, 2 * st[j].taps * sizeof(double));
      st[j].head = 0;
      st[j].samples = 0;
    }
    for (i = 0; i < warm; ++i)  /* head[] is ordered outward from the edge */
      (void)feed(ctx, c, 0, ctx->head[L - 1 - i], &ctx->frame[c]);
    for (j = 0; j < ctx->info.stages; ++j)
      st[j].samples = 0;
    for (i = 0; i < P; ++i)     /* the newest P, oldest first */
      ctx->pre[(size_t)c * P + i] = ctx->head[P - 1 - i];
  }
  ctx->holding = 0;
  ctx->replaying = 1;
  ctx->replay_pos = 0;
  /* An empty stream has no edges: no continued decisions are replayed, so
   * no extra samples appear (finish wants none). */
  ctx->replay_end = n ? P + n : 0;
}

/* Feed the continued decisions before the start (replay index < pre_len),
 * then the held decisions (index pre_len + k for decision k), with the
 * ordinary output accounting of the streaming paths, up to limit outputs. */
static size_t replay_held(lsx_dsd_reconstruction *ctx, edge_feed feed,
                          double *pcm, size_t limit)
{
  size_t produced = 0;
  while (ctx->replay_pos < ctx->replay_end && produced < limit) {
    unsigned c;
    int got = 0;
    for (c = 0; c < ctx->info.channels; ++c) {
      const uint64_t k = ctx->replay_pos;
      const double x = k < ctx->pre_len ? ctx->pre[(size_t)c * ctx->pre_len + k]
          : hist_bit(ctx, c, k - ctx->pre_len) ? 1.0 : -1.0;
      int event = feed(ctx, c, 0, x, &ctx->frame[c]);
      if (!c) got = event;
    }
    if (got) {
      uint64_t index = ctx->raw_outputs++;
      if (index >= ctx->info.discard_frames) {
        for (c = 0; c < ctx->info.channels; ++c)
          pcm[produced * ctx->info.channels + c] = ctx->frame[c];
        ++ctx->emitted;
        ++produced;
      }
    }
    ++ctx->replay_pos;
  }
  if (ctx->replay_pos == ctx->replay_end) ctx->replaying = 0;
  return produced;
}

/* Once finish starts, edge[c] contains only a recognized trailing cycle,
 * or zero, in which case tail[] holds the forward linear prediction (or
 * numeric zero if it was unavailable). Stage 0's sample count is the
 * chronological native clock since the replay began, so it includes the
 * pre_len continued decisions and prior padding; subtract those and the
 * accepted real count to continue even across an interrupted finish call. */
static double edge_padding(const lsx_dsd_reconstruction *ctx, unsigned c)
{
  uint64_t k;
  k = ctx->stages[(size_t)c * ctx->info.stages].samples - ctx->pre_len -
      ctx->real_frames;
  if (!ctx->edge[c])
    return k < ctx->tail_len ? ctx->tail[(size_t)c * ctx->tail_len + k] : 0.0;
  return (ctx->edge[c] >> (7u - (k & 7u))) & 1u ? 1.0 : -1.0;
}

/* Capture only the final 64 newly accepted decisions per call, excluding
 * any prefix already recorded by the direct feed. Larger caller blocks
 * therefore do not add rolling-window stores to every native input bit. */
static size_t suffix_start(const lsx_dsd_reconstruction *ctx, size_t consumed)
{
  uint64_t first = ctx->real_frames - consumed;
  size_t start = consumed > LSX_DSD_EDGE_BITS ? consumed - LSX_DSD_EDGE_BITS : 0;
  if (first < LSX_DSD_EDGE_BITS) {
    size_t prefix = (size_t)(LSX_DSD_EDGE_BITS - first);
    if (prefix > consumed) prefix = consumed;
    if (start < prefix) start = prefix;
  }
  return start;
}

/* scalar directly bound: feed one sample through a mono cascade.  Stage phases are common to all
 * channels, hence their output flags must agree for each interleaved frame. */
static int feed_scalar(lsx_dsd_reconstruction *ctx, unsigned channel, unsigned j,
                double x, double *result)
{
  stage_state *st = &ctx->stages[(size_t)channel * ctx->info.stages + j];
  const size_t head = st->head, L = st->taps;
  st->ring[head] = x;
  st->ring[head + L] = x; /* mirrored halo */
  st->head = head + 1 == L ? 0 : head + 1;
  if ((st->samples++ & 1u) != st->phase) return 0;
  x = st->halfband ? lsx_dsd_fir_halfband57(st->h, st->ring + head + 1)
      : lsx_dsd_fir_scalar(st->h, L, st->ring + head + 1, 0);
  if (j + 1 == ctx->info.stages) {
    *result = x;
    return 1;
  }
  return feed_scalar(ctx, channel, j + 1, x, result);
}

static int accept_frame_scalar(lsx_dsd_reconstruction *ctx, const sox_sample_t *bits,
                        int pad, double *pcm, size_t destination)
{
  unsigned c;
  int produced = 0;
  for (c = 0; c < ctx->info.channels; ++c) {
    int got;
    double x = pad ? edge_padding(ctx, c) : (bits[c] == SOX_SAMPLE_MAX ? 1.0 : -1.0);
    got = feed_scalar(ctx, c, 0, x, &ctx->frame[c]);
    if (!c) produced = got;
    /* Each channel shares stage clocks; no channel-specific phase drift. */
  }
  if (produced) {
    uint64_t index = ctx->raw_outputs++;
    if (index >= ctx->info.discard_frames) {
      for (c = 0; c < ctx->info.channels; ++c)
        pcm[destination * ctx->info.channels + c] = ctx->frame[c];
      ++ctx->emitted;
      return 1;
    }
  }
  return 0;
}

#if defined(HAVE_DSD_SSE2)
/* sse2 directly bound: feed one sample through a mono cascade.  Stage phases are common to all
 * channels, hence their output flags must agree for each interleaved frame. */
static int feed_sse2(lsx_dsd_reconstruction *ctx, unsigned channel, unsigned j,
                double x, double *result)
{
  stage_state *st = &ctx->stages[(size_t)channel * ctx->info.stages + j];
  const size_t head = st->head, L = st->taps;
  st->ring[head] = x;
  st->ring[head + L] = x; /* mirrored halo */
  st->head = head + 1 == L ? 0 : head + 1;
  if ((st->samples++ & 1u) != st->phase) return 0;
  x = st->halfband ? lsx_dsd_fir_halfband57(st->h, st->ring + head + 1)
      : lsx_dsd_fir_sse2_direct(st->h, L, st->ring + head + 1, 0);
  if (j + 1 == ctx->info.stages) {
    *result = x;
    return 1;
  }
  return feed_sse2(ctx, channel, j + 1, x, result);
}

static int accept_frame_sse2(lsx_dsd_reconstruction *ctx, const sox_sample_t *bits,
                        int pad, double *pcm, size_t destination)
{
  unsigned c;
  int produced = 0;
  for (c = 0; c < ctx->info.channels; ++c) {
    int got;
    double x = pad ? edge_padding(ctx, c) : (bits[c] == SOX_SAMPLE_MAX ? 1.0 : -1.0);
    got = feed_sse2(ctx, c, 0, x, &ctx->frame[c]);
    if (!c) produced = got;
    /* Each channel shares stage clocks; no channel-specific phase drift. */
  }
  if (produced) {
    uint64_t index = ctx->raw_outputs++;
    if (index >= ctx->info.discard_frames) {
      for (c = 0; c < ctx->info.channels; ++c)
        pcm[destination * ctx->info.channels + c] = ctx->frame[c];
      ++ctx->emitted;
      return 1;
    }
  }
  return 0;
}

#endif
#if defined(HAVE_DSD_AVX1)
/* avx1 directly bound: feed one sample through a mono cascade.  Stage phases are common to all
 * channels, hence their output flags must agree for each interleaved frame. */
static int feed_avx1(lsx_dsd_reconstruction *ctx, unsigned channel, unsigned j,
                double x, double *result)
{
  stage_state *st = &ctx->stages[(size_t)channel * ctx->info.stages + j];
  const size_t head = st->head, L = st->taps;
  st->ring[head] = x;
  st->ring[head + L] = x; /* mirrored halo */
  st->head = head + 1 == L ? 0 : head + 1;
  if ((st->samples++ & 1u) != st->phase) return 0;
  x = st->halfband ? lsx_dsd_fir_halfband57(st->h, st->ring + head + 1)
      : lsx_dsd_fir_avx1_direct(st->h, L, st->ring + head + 1, 0);
  if (j + 1 == ctx->info.stages) {
    *result = x;
    return 1;
  }
  return feed_avx1(ctx, channel, j + 1, x, result);
}

static int accept_frame_avx1(lsx_dsd_reconstruction *ctx, const sox_sample_t *bits,
                        int pad, double *pcm, size_t destination)
{
  unsigned c;
  int produced = 0;
  for (c = 0; c < ctx->info.channels; ++c) {
    int got;
    double x = pad ? edge_padding(ctx, c) : (bits[c] == SOX_SAMPLE_MAX ? 1.0 : -1.0);
    got = feed_avx1(ctx, c, 0, x, &ctx->frame[c]);
    if (!c) produced = got;
    /* Each channel shares stage clocks; no channel-specific phase drift. */
  }
  if (produced) {
    uint64_t index = ctx->raw_outputs++;
    if (index >= ctx->info.discard_frames) {
      for (c = 0; c < ctx->info.channels; ++c)
        pcm[destination * ctx->info.channels + c] = ctx->frame[c];
      ++ctx->emitted;
      return 1;
    }
  }
  return 0;
}

#endif
#if defined(HAVE_DSD_AVX2)
/* avx2 directly bound: feed one sample through a mono cascade.  Stage phases are common to all
 * channels, hence their output flags must agree for each interleaved frame. */
static int feed_avx2(lsx_dsd_reconstruction *ctx, unsigned channel, unsigned j,
                double x, double *result)
{
  stage_state *st = &ctx->stages[(size_t)channel * ctx->info.stages + j];
  const size_t head = st->head, L = st->taps;
  st->ring[head] = x;
  st->ring[head + L] = x; /* mirrored halo */
  st->head = head + 1 == L ? 0 : head + 1;
  if ((st->samples++ & 1u) != st->phase) return 0;
  x = st->halfband ? lsx_dsd_fir_halfband57(st->h, st->ring + head + 1)
      : lsx_dsd_fir_avx2_direct(st->h, L, st->ring + head + 1, 0);
  if (j + 1 == ctx->info.stages) {
    *result = x;
    return 1;
  }
  return feed_avx2(ctx, channel, j + 1, x, result);
}

static int accept_frame_avx2(lsx_dsd_reconstruction *ctx, const sox_sample_t *bits,
                        int pad, double *pcm, size_t destination)
{
  unsigned c;
  int produced = 0;
  for (c = 0; c < ctx->info.channels; ++c) {
    int got;
    double x = pad ? edge_padding(ctx, c) : (bits[c] == SOX_SAMPLE_MAX ? 1.0 : -1.0);
    got = feed_avx2(ctx, c, 0, x, &ctx->frame[c]);
    if (!c) produced = got;
    /* Each channel shares stage clocks; no channel-specific phase drift. */
  }
  if (produced) {
    uint64_t index = ctx->raw_outputs++;
    if (index >= ctx->info.discard_frames) {
      for (c = 0; c < ctx->info.channels; ++c)
        pcm[destination * ctx->info.channels + c] = ctx->frame[c];
      ++ctx->emitted;
      return 1;
    }
  }
  return 0;
}

#endif
#if defined(HAVE_DSD_AVX512)
/* P13: the AVX-512F direct FIR belongs to the same stateful decimation
 * cascade as scalar/SSE2/AVX1/AVX2. Selecting the descriptor without this
 * graph binding would accept the forced tier at creation but reject every
 * input frame. Keep stage clocks, mirrored history, padding and emission
 * accounting identical to the existing optimized paths. */
static int feed_avx512(lsx_dsd_reconstruction *ctx, unsigned channel, unsigned j,
                    double x, double *result)
{
  stage_state *st = &ctx->stages[(size_t)channel * ctx->info.stages + j];
  const size_t head = st->head, L = st->taps;
  st->ring[head] = x;
  st->ring[head + L] = x;
  st->head = head + 1 == L ? 0 : head + 1;
  if ((st->samples++ & 1u) != st->phase) return 0;
  x = st->halfband ? lsx_dsd_fir_halfband57(st->h, st->ring + head + 1)
      : lsx_dsd_fir_avx512_direct(st->h, L, st->ring + head + 1, 0);
  if (j + 1 == ctx->info.stages) {
    *result = x;
    return 1;
  }
  return feed_avx512(ctx, channel, j + 1, x, result);
}

static int accept_frame_avx512(lsx_dsd_reconstruction *ctx, const sox_sample_t *bits,
                             int pad, double *pcm, size_t destination)
{
  unsigned c;
  int produced = 0;
  for (c = 0; c < ctx->info.channels; ++c) {
    int got;
    double x = pad ? edge_padding(ctx, c) : (bits[c] == SOX_SAMPLE_MAX ? 1.0 : -1.0);
    got = feed_avx512(ctx, c, 0, x, &ctx->frame[c]);
    if (!c) produced = got;
  }
  if (produced) {
    uint64_t index = ctx->raw_outputs++;
    if (index >= ctx->info.discard_frames) {
      for (c = 0; c < ctx->info.channels; ++c)
        pcm[destination * ctx->info.channels + c] = ctx->frame[c];
      ++ctx->emitted;
      return 1;
    }
  }
  return 0;
}
#endif
static edge_feed select_feed(const lsx_dsd_reconstruction *ctx)
{
  if (ctx->fir == &lsx_dsd_kernel_scalar) return feed_scalar;
#if defined(HAVE_DSD_SSE2)
  if (ctx->fir == &lsx_dsd_kernel_sse2) return feed_sse2;
#endif
#if defined(HAVE_DSD_AVX1)
  if (ctx->fir == &lsx_dsd_kernel_avx1) return feed_avx1;
#endif
#if defined(HAVE_DSD_AVX2)
  if (ctx->fir == &lsx_dsd_kernel_avx2) return feed_avx2;
#endif
#if defined(HAVE_DSD_AVX512)
  if (ctx->fir == &lsx_dsd_kernel_avx512) return feed_avx512;
#endif
  return NULL;
}



/* Include every continued native decision in the stage-0 clock bound.
 * The leading and trailing frame counts were bounded by set_edge_frames;
 * D and the filter support come from the finite profile table. */
uint64_t lsx_dsd_reconstruction_real_frame_limit(const lsx_dsd_reconstruction *ctx)
{
  return UINT64_MAX - ctx->info.delay_native_frames - ctx->info.factor -
      ctx->pre_len - ctx->post_frames * ctx->info.factor;
}

static int frame_extent_valid(const lsx_dsd_reconstruction *ctx,
    size_t frames, size_t width)
{
  return frames <= SIZE_MAX / width / ctx->info.channels;
}

sox_dsd_status_t lsx_dsd_reconstruction_process(
    lsx_dsd_reconstruction *ctx, const sox_sample_t *bits,
    size_t *input_frames, double *pcm, size_t *output_frames)
{
  size_t avail, limit, consumed = 0, produced = 0;
  if (!ctx) return SOX_DSD_BAD_ARGUMENT;
  if (!input_frames || !output_frames) {
    ctx->error = SOX_DSD_BAD_ARGUMENT;
    return ctx->error;
  }
  avail = *input_frames;
  limit = *output_frames;
  *input_frames = *output_frames = 0;
  if (ctx->error) return ctx->error;
  if (ctx->finish_started) return SOX_DSD_BAD_ARGUMENT;
  if (!limit) return SOX_DSD_NEED_OUTPUT; /* no validation/state mutation */
  if ((avail && !bits) || !pcm) {
    ctx->error = SOX_DSD_BAD_ARGUMENT;
    return ctx->error;
  }
  /* Reserve integer headroom for the longest finite tail, even for unknown EOF. */
  if (ctx->real_frames > lsx_dsd_reconstruction_real_frame_limit(ctx) ||
      avail > lsx_dsd_reconstruction_real_frame_limit(ctx) - ctx->real_frames ||
      !frame_extent_valid(ctx, avail, sizeof(*bits)) ||
      !frame_extent_valid(ctx, limit, sizeof(*pcm))) {
    ctx->error = SOX_DSD_NUMERIC_ERROR;
    return ctx->error;
  }
  size_t from;
  edge_feed feed = select_feed(ctx);
  if (!feed) return SOX_DSD_UNSUPPORTED;
  /* Start hold: store, validate and count decisions; no cascade feed. */
  while (ctx->holding && consumed < avail && ctx->real_frames < ctx->hist_bits) {
    unsigned c;
    const sox_sample_t *frame = bits + consumed * ctx->info.channels;
    for (c = 0; c < ctx->info.channels; ++c) {
      if (frame[c] != SOX_SAMPLE_MAX && frame[c] != -SOX_SAMPLE_MAX) {
        ctx->error = SOX_DSD_BAD_ARGUMENT;
        *input_frames = consumed; *output_frames = produced;
        return SOX_DSD_BAD_ARGUMENT;
      }
    }
    if (ctx->real_frames < LSX_DSD_EDGE_BITS)
      for (c = 0; c < ctx->info.channels; ++c)
        ctx->edge[c] = (ctx->edge[c] << 1) | (frame[c] == SOX_SAMPLE_MAX);
    ++consumed; ++ctx->real_frames;
  }
  from = 0;
  {
    const size_t to = consumed;
    /* validated +/-SOX_SAMPLE_MAX: +MAX has a clear sign bit */
    LSX_DSD_HIST_RECORD(((uint32_t)bits[i_ * ctx->info.channels + c_] >> 31) ^ 1u);
  }
  if (ctx->holding && ctx->real_frames == ctx->hist_bits) {
    hist_flush(ctx);
    start_edges(ctx, feed);
  }
  if (ctx->replaying) produced += replay_held(ctx, feed, pcm, limit - produced);
  from = consumed;
  if (ctx->holding || ctx->replaying) goto record;
#define LSX_DSD_STREAM_FRAMES(ACCEPT) do {                                   \
  while (consumed < avail && produced < limit) {                            \
    unsigned c;                                                             \
    const sox_sample_t *frame = bits + consumed * ctx->info.channels;       \
    for (c = 0; c < ctx->info.channels; ++c) {                               \
      if (frame[c] != SOX_SAMPLE_MAX && frame[c] != -SOX_SAMPLE_MAX) {       \
        ctx->error = SOX_DSD_BAD_ARGUMENT;                                  \
        *input_frames = consumed; *output_frames = produced;                \
        return SOX_DSD_BAD_ARGUMENT;                                        \
      }                                                                     \
    }                                                                       \
    produced += ACCEPT(ctx, frame, 0, pcm, produced);                       \
    ++consumed; ++ctx->real_frames;                                         \
  }                                                                         \
} while (0)
  if (ctx->fir == &lsx_dsd_kernel_scalar)
    LSX_DSD_STREAM_FRAMES(accept_frame_scalar);
#if defined(HAVE_DSD_SSE2)
  else if (ctx->fir == &lsx_dsd_kernel_sse2)
    LSX_DSD_STREAM_FRAMES(accept_frame_sse2);
#endif
#if defined(HAVE_DSD_AVX1)
  else if (ctx->fir == &lsx_dsd_kernel_avx1)
    LSX_DSD_STREAM_FRAMES(accept_frame_avx1);
#endif
#if defined(HAVE_DSD_AVX2)
  else if (ctx->fir == &lsx_dsd_kernel_avx2)
    LSX_DSD_STREAM_FRAMES(accept_frame_avx2);
#endif
#if defined(HAVE_DSD_AVX512)
  else if (ctx->fir == &lsx_dsd_kernel_avx512)
    LSX_DSD_STREAM_FRAMES(accept_frame_avx512);
#endif
  else return SOX_DSD_UNSUPPORTED;
#undef LSX_DSD_STREAM_FRAMES
  {
    const size_t to = consumed;
    /* validated +/-SOX_SAMPLE_MAX: +MAX has a clear sign bit */
    LSX_DSD_HIST_RECORD(((uint32_t)bits[i_ * ctx->info.channels + c_] >> 31) ^ 1u);
  }
record:
  {
    size_t i;
    unsigned c;
    for (i = suffix_start(ctx, consumed); i < consumed; ++i)
      for (c = 0; c < ctx->info.channels; ++c)
        ctx->edge[c] = (ctx->edge[c] << 1) |
            (bits[i * ctx->info.channels + c] == SOX_SAMPLE_MAX);
  }
  *input_frames = consumed;
  *output_frames = produced;
  if (consumed < avail || ctx->replaying) return SOX_DSD_NEED_OUTPUT;
  return SOX_DSD_NEED_INPUT;
}

/* P16 first-stage ingestion. The address calculation reads *one bit*
 * directly from the borrowed layout; its numerical value and selected FIR
 * function are exactly those of the existing expanded front end. There is no
 * int32 graph block, coefficient table, independent phase or output queue. */
sox_dsd_status_t lsx_dsd_reconstruction_process_packed(
    lsx_dsd_reconstruction *ctx, const sox_dsd_packed_block_t *b, size_t start,
    size_t *input_frames, double *pcm, size_t *output_frames)
{
  size_t avail, limit, consumed = 0, produced = 0;
  if (!ctx) return SOX_DSD_BAD_ARGUMENT;
  if (!input_frames || !output_frames)
    return ctx->error = SOX_DSD_BAD_ARGUMENT;
  avail = *input_frames;
  limit = *output_frames;
  *input_frames = *output_frames = 0;
  if (ctx->error) return ctx->error;
  if (ctx->finish_started) return SOX_DSD_BAD_ARGUMENT;
  if (!limit) return SOX_DSD_NEED_OUTPUT;
  if (!pcm || !b || !lsx_dsd_packed_validate(b) ||
      b->channels != ctx->info.channels || start > b->frames ||
      avail > b->frames - start)
    return ctx->error = SOX_DSD_BAD_ARGUMENT;
  if (ctx->real_frames > lsx_dsd_reconstruction_real_frame_limit(ctx) ||
      avail > lsx_dsd_reconstruction_real_frame_limit(ctx) - ctx->real_frames ||
      !frame_extent_valid(ctx, limit, sizeof(*pcm)))
    return ctx->error = SOX_DSD_NUMERIC_ERROR;
  size_t from;
  edge_feed feed = select_feed(ctx);
  if (!feed) return SOX_DSD_UNSUPPORTED;
  while (ctx->holding && consumed < avail && ctx->real_frames < ctx->hist_bits) {
    unsigned c;
    if (ctx->real_frames < LSX_DSD_EDGE_BITS)
      for (c = 0; c < ctx->info.channels; ++c)
        ctx->edge[c] = (ctx->edge[c] << 1) | lsx_dsd_packed_bit(b, start + consumed, c);
    ++consumed; ++ctx->real_frames;
  }
  from = 0;
  {
    const size_t to = consumed;
    LSX_DSD_HIST_RECORD(lsx_dsd_packed_bit(b, start + i_, c_));
  }
  if (ctx->holding && ctx->real_frames == ctx->hist_bits) {
    hist_flush(ctx);
    start_edges(ctx, feed);
  }
  if (ctx->replaying) produced += replay_held(ctx, feed, pcm, limit - produced);
  from = consumed;
  if (ctx->holding || ctx->replaying) goto record;
#define LSX_DSD_STREAM_PACKED(FEED) do {                                    \
  while (consumed < avail && produced < limit) {                            \
    unsigned c;                                                             \
    int got = 0;                                                            \
    for (c = 0; c < ctx->info.channels; ++c) {                               \
      unsigned bit = lsx_dsd_packed_bit(b,start+consumed,c);                \
      double x = bit ? 1.0 : -1.0;                                          \
      int event = FEED(ctx,c,0,x,&ctx->frame[c]);                            \
      if (!c) got = event;                                                  \
    }                                                                       \
    if (got) {                                                              \
      uint64_t index = ctx->raw_outputs++;                                  \
      if (index >= ctx->info.discard_frames) {                               \
        for (c = 0; c < ctx->info.channels; ++c)                              \
          pcm[produced * ctx->info.channels + c] = ctx->frame[c];            \
        ++ctx->emitted;                                                     \
        ++produced;                                                         \
      }                                                                     \
    }                                                                       \
    ++consumed; ++ctx->real_frames;                                         \
  }                                                                         \
} while (0)
  if (ctx->fir == &lsx_dsd_kernel_scalar)
    LSX_DSD_STREAM_PACKED(feed_scalar);
#if defined(HAVE_DSD_SSE2)
  else if (ctx->fir == &lsx_dsd_kernel_sse2)
    LSX_DSD_STREAM_PACKED(feed_sse2);
#endif
#if defined(HAVE_DSD_AVX1)
  else if (ctx->fir == &lsx_dsd_kernel_avx1)
    LSX_DSD_STREAM_PACKED(feed_avx1);
#endif
#if defined(HAVE_DSD_AVX2)
  else if (ctx->fir == &lsx_dsd_kernel_avx2)
    LSX_DSD_STREAM_PACKED(feed_avx2);
#endif
#if defined(HAVE_DSD_AVX512)
  else if (ctx->fir == &lsx_dsd_kernel_avx512)
    LSX_DSD_STREAM_PACKED(feed_avx512);
#endif
  else return SOX_DSD_UNSUPPORTED;
#undef LSX_DSD_STREAM_PACKED
  {
    const size_t to = consumed;
    LSX_DSD_HIST_RECORD(lsx_dsd_packed_bit(b, start + i_, c_));
  }
record:
  {
    size_t i;
    unsigned c;
    for (i = suffix_start(ctx, consumed); i < consumed; ++i)
      for (c = 0; c < ctx->info.channels; ++c)
        ctx->edge[c] = (ctx->edge[c] << 1) |
            lsx_dsd_packed_bit(b, start + i, c);
  }
  *input_frames = consumed;
  *output_frames = produced;
  return consumed < avail || ctx->replaying ? SOX_DSD_NEED_OUTPUT : SOX_DSD_NEED_INPUT;
}

sox_dsd_status_t lsx_dsd_reconstruction_finish(
    lsx_dsd_reconstruction *ctx, double *pcm, size_t *output_frames)
{
  size_t capacity, produced = 0;
  if (!ctx) return SOX_DSD_BAD_ARGUMENT;
  if (!output_frames) {
    ctx->error = SOX_DSD_BAD_ARGUMENT;
    return ctx->error;
  }
  capacity = *output_frames;
  *output_frames = 0;
  if (ctx->error) return ctx->error;
  if (ctx->done) return SOX_DSD_DONE;
  if (capacity && !pcm) {
    ctx->error = SOX_DSD_BAD_ARGUMENT;
    return ctx->error;
  }
  if (!capacity) return SOX_DSD_NEED_OUTPUT;
  if (!frame_extent_valid(ctx, capacity, sizeof(*pcm)) ||
      ctx->real_frames > lsx_dsd_reconstruction_real_frame_limit(ctx))
    return ctx->error = SOX_DSD_NUMERIC_ERROR;
  if (!ctx->finish_started) {
    const uint64_t D = ctx->info.factor;
    uint64_t wanted = ctx->real_frames / D + (ctx->real_frames % D != 0);
    /* Index arithmetic for lookahead cannot wrap at the uint64 limit. */
    if (wanted && (wanted - 1 > (UINT64_MAX - ctx->info.delay_native_frames) / D ||
                   wanted > UINT64_MAX - ctx->pre_frames - ctx->post_frames)) {
      ctx->error = SOX_DSD_NUMERIC_ERROR;
      return SOX_DSD_NUMERIC_ERROR;
    }
    /* Extra edge samples, if requested, exist only around a nonempty stream. */
    if (wanted) wanted += ctx->pre_frames + ctx->post_frames;
    unsigned c;
    edge_feed feed = select_feed(ctx);
    if (!feed) return SOX_DSD_UNSUPPORTED;
    hist_flush(ctx);
    if (ctx->holding) start_edges(ctx, feed); /* stream shorter than the hold */
    for (c = 0; c < ctx->info.channels; ++c) {
      if (ctx->reference_boundary) {
        ctx->edge[c]=0;
        memset(ctx->tail+(size_t)c*ctx->tail_len,0,(size_t)ctx->tail_len*sizeof(double));
        continue;
      }
      ctx->edge[c] = ctx->real_frames >= LSX_DSD_EDGE_BITS ?
          idle_cycle(ctx->edge[c]) : 0;
      if (ctx->edge[c]) { /* the trailing cycle must cover the support too */
        const uint64_t have = ctx->real_frames < ctx->hist_bits ?
            ctx->real_frames : ctx->hist_bits;
        const uint64_t k = have < ctx->warm_len ? have : ctx->warm_len;
        uint64_t d;
        for (d = LSX_DSD_EDGE_BITS; d < k; ++d)
          if (hist_bit(ctx, c, ctx->real_frames - 1u - d) !=
              ((ctx->edge[c] >> (unsigned)(d & 7u)) & 1u)) {
            ctx->edge[c] = 0;
            break;
          }
      }
      if (!ctx->edge[c]) {
        const uint64_t n = ctx->real_frames < ctx->hist_bits ?
            ctx->real_frames : ctx->hist_bits;
        double *t = ctx->tail + (size_t)c * ctx->tail_len;
        hist_linear(ctx, c, ctx->real_frames - n, n);
        if (!lsx_dsd_edge_predict_bits(ctx->lin, (size_t)n, LSX_DSD_EDGE_END,
                                       t, (size_t)ctx->tail_len, ctx->work))
          memset(t, 0, (size_t)ctx->tail_len * sizeof(double));
      }
    }
    ctx->wanted = wanted;
    ctx->finish_started = 1;
  }
  if (ctx->replaying) {
    produced += replay_held(ctx, select_feed(ctx), pcm, capacity);
    if (ctx->replaying) {
      *output_frames = produced;
      return SOX_DSD_NEED_OUTPUT;
    }
  }
#define LSX_DSD_FINISH_FRAMES(ACCEPT) do {                                   \
  while (produced < capacity && ctx->emitted < ctx->wanted)                 \
    produced += ACCEPT(ctx, NULL, 1, pcm, produced);                        \
} while (0)
  if (ctx->fir == &lsx_dsd_kernel_scalar)
    LSX_DSD_FINISH_FRAMES(accept_frame_scalar);
#if defined(HAVE_DSD_SSE2)
  else if (ctx->fir == &lsx_dsd_kernel_sse2)
    LSX_DSD_FINISH_FRAMES(accept_frame_sse2);
#endif
#if defined(HAVE_DSD_AVX1)
  else if (ctx->fir == &lsx_dsd_kernel_avx1)
    LSX_DSD_FINISH_FRAMES(accept_frame_avx1);
#endif
#if defined(HAVE_DSD_AVX2)
  else if (ctx->fir == &lsx_dsd_kernel_avx2)
    LSX_DSD_FINISH_FRAMES(accept_frame_avx2);
#endif
#if defined(HAVE_DSD_AVX512)
  else if (ctx->fir == &lsx_dsd_kernel_avx512)
    LSX_DSD_FINISH_FRAMES(accept_frame_avx512);
#endif
  else return SOX_DSD_UNSUPPORTED;
#undef LSX_DSD_FINISH_FRAMES
  *output_frames = produced;
  if (ctx->emitted == ctx->wanted) {
    ctx->done = 1;
    return SOX_DSD_DONE;
  }
  return SOX_DSD_NEED_OUTPUT;
}


sox_dsd_status_t lsx_dsd_reconstruction_info_get(
    const lsx_dsd_reconstruction *ctx, lsx_dsd_reconstruction_info *out)
{
  if (!ctx || !out) return SOX_DSD_BAD_ARGUMENT;
  *out = ctx->info;
  return SOX_DSD_OK;
}

/* Zero-spill pairing, edge-only reference (OI-W2-02). Two contexts of the
 * same configuration whose filter state is identical produce identical
 * words from identical native input until finish: a FIR cascade forgets the
 * edge history once it has left every stage ring. The paired decoder runs
 * the reference only until that point, then copies the continued words, and
 * restores the reference from the continued state when finish starts. */
static int same_configuration(const lsx_dsd_reconstruction *a,
    const lsx_dsd_reconstruction *b)
{
  return a->info.channels == b->info.channels && a->info.stages == b->info.stages &&
      a->info.factor == b->info.factor && a->fir == b->fir &&
      a->hist_words == b->hist_words && a->hist_bits == b->hist_bits &&
      a->pre_len == b->pre_len && a->tail_len == b->tail_len &&
      a->warm_len == b->warm_len;
}

int lsx_dsd_reconstruction_state_equal(const lsx_dsd_reconstruction *a,
    const lsx_dsd_reconstruction *b)
{
  size_t i, n;
  unsigned c;
  if (!a || !b || !same_configuration(a, b) || a->error || b->error ||
      a->holding || b->holding || a->replaying || b->replaying ||
      a->finish_started || b->finish_started ||
      a->real_frames != b->real_frames || a->emitted != b->emitted ||
      a->raw_outputs != b->raw_outputs)
    return 0;
  n = (size_t)a->info.stages * a->info.channels;
  for (i = 0; i < n; ++i) {
    const stage_state *x = &a->stages[i], *y = &b->stages[i];
    /* Compare the logical window (the mirrored halo makes it contiguous
     * from head); the continued context's priming rotates its rings. */
    if (x->taps != y->taps || x->samples != y->samples ||
        memcmp(x->ring + x->head, y->ring + y->head, x->taps * sizeof(double)))
      return 0;
  }
  for (c = 0; c < a->info.channels; ++c)
    if (memcmp(&a->frame[c], &b->frame[c], sizeof(double))) return 0;
  return 1;
}

/* Make dst's mutable state a copy of src's (same configuration), keeping
 * dst's boundary mode and its zero leading continuation. */
sox_dsd_status_t lsx_dsd_reconstruction_copy_state(lsx_dsd_reconstruction *dst,
    const lsx_dsd_reconstruction *src)
{
  size_t i, n;
  if (!dst || !src || !same_configuration(dst, src) || src->error || dst->error ||
      src->holding || src->replaying || src->finish_started || dst->finish_started)
    return SOX_DSD_BAD_ARGUMENT;
  n = (size_t)src->info.stages * src->info.channels;
  for (i = 0; i < n; ++i) {
    stage_state *x = &dst->stages[i];
    const stage_state *y = &src->stages[i];
    if (x->taps != y->taps) return SOX_DSD_BAD_ARGUMENT;
    memcpy(x->ring, y->ring, 2 * y->taps * sizeof(double));
    x->head = y->head;
    x->samples = y->samples;
  }
  memcpy(dst->frame, src->frame, src->info.channels * sizeof(*dst->frame));
  memcpy(dst->hist, src->hist, (size_t)src->info.channels * src->hist_words * sizeof(uint64_t));
  memcpy(dst->acc, src->acc, src->info.channels * sizeof(uint64_t));
  memcpy(dst->edge, src->edge, src->info.channels * sizeof(uint64_t));
  dst->acc_word = src->acc_word;
  dst->acc_n = src->acc_n;
  dst->real_frames = src->real_frames;
  dst->emitted = src->emitted;
  dst->raw_outputs = src->raw_outputs;
  dst->wanted = src->wanted;
  dst->done = src->done;
  dst->holding = src->holding;
  dst->replaying = src->replaying;
  dst->replay_pos = src->replay_pos;
  dst->replay_end = src->replay_end;
  return SOX_DSD_OK;
}

void lsx_dsd_reconstruction_destroy(lsx_dsd_reconstruction *ctx)
{
  if (!ctx) return;
  lsx_dsd_free(ctx->histories_raw);
  lsx_dsd_free(ctx->hist);
  lsx_dsd_free(ctx->lin);
  lsx_dsd_free(ctx->acc);
  lsx_dsd_free(ctx->tail);
  lsx_dsd_free(ctx->head);
  lsx_dsd_free(ctx->pre);
  lsx_dsd_free(ctx->work);
  lsx_dsd_free(ctx->stages);
  lsx_dsd_free(ctx->frame);
  lsx_dsd_free(ctx);
}
