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
#include "dsd_fir_batch.h"
#include "dsd_edge.h"
#include "dsd_cascade.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define LSX_DSD_MAX_STAGES 8
#define MAX_TAPS 257 /* the longest bank below */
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
  lsx_dsd_fir_single_fn direct; /* the tier's own FIR, as feed_* call it */
  int avx;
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
  /* Long spans between the edges (dsd_cascade.h). The scratch is optional:
   * it is taken at the first span, if the budget has room for it. */
  lsx_dsd_cascade_plan plan;
  double *span; void *span_raw;
  unsigned span_refused;
  /* Cascade outputs computed elsewhere for the block given next, one for
   * every D of its frames; those for frames [ahead_from, ahead_to) count.
   * Taking them leaves the rings behind: they are rebuilt before their next
   * use from the decision history. */
  const double *ahead;
  size_t ahead_from, ahead_to;
  unsigned stale;
  uint64_t edge[];     /* one chronological 64-bit window per channel */
};

static const bank hb = {lsx_dsd_coeff_halfband, 57, 1};
static const bank m64 = {lsx_dsd_coeff_master64_256, 117, 0};
static const bank m128 = {lsx_dsd_coeff_master128, 153, 0};
static const bank m112_256_1024 = {lsx_dsd112_decoder_master256_1024, 229, 0};
static const bank m112_512 = {lsx_dsd112_decoder_master512, 153, 0};
static const bank wide = {lsx_dsd_coeff_wideband, 257, 0};

static lsx_dsd_fir_single_fn select_direct(const lsx_dsd_kernel *fir)
{
#if defined(HAVE_DSD_SSE2)
  if (fir == &lsx_dsd_kernel_sse2) return lsx_dsd_fir_sse2_direct;
#endif
#if defined(HAVE_DSD_AVX1)
  if (fir == &lsx_dsd_kernel_avx1) return lsx_dsd_fir_avx1_direct;
#endif
#if defined(HAVE_DSD_AVX2)
  if (fir == &lsx_dsd_kernel_avx2) return lsx_dsd_fir_avx2_direct;
#endif
#if defined(HAVE_DSD_AVX512)
  if (fir == &lsx_dsd_kernel_avx512) return lsx_dsd_fir_avx512_direct;
#endif
  return fir == &lsx_dsd_kernel_scalar ? lsx_dsd_fir_scalar : NULL;
}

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

static void plan_spans(lsx_dsd_reconstruction *, const char *);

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
  ctx->direct = select_direct(ctx->fir);
  ctx->avx = (ctx->fir->required_features & (LSX_DSD_CPU_AVX1 | LSX_DSD_CPU_AVX2 | LSX_DSD_CPU_AVX512F)) != 0;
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
  plan_spans(ctx, kernel_fir);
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

/* Feed one sample through a mono cascade: held, continued and padding
 * decisions at the two ends of the stream. Stage phases are common to all
 * channels, hence their output flags must agree for each interleaved frame.
 * One function per tier, with a direct call of its FIR. */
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

#if defined(HAVE_DSD_SSE2)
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

#endif
#if defined(HAVE_DSD_AVX1)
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

#endif
#if defined(HAVE_DSD_AVX2)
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

#endif
#if defined(HAVE_DSD_AVX512)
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

/* One frame of trailing padding through every channel. */
static int accept_padding(lsx_dsd_reconstruction *ctx, edge_feed feed,
                          double *pcm, size_t destination)
{
  unsigned c;
  int produced = 0;
  for (c = 0; c < ctx->info.channels; ++c) {
    const int got = feed(ctx, c, 0, edge_padding(ctx, c), &ctx->frame[c]);
    if (!c) produced = got;
    /* Each channel shares stage clocks; no channel-specific phase drift. */
  }
  if (!produced || ctx->raw_outputs++ < ctx->info.discard_frames) return 0;
  memcpy(pcm + destination * ctx->info.channels, ctx->frame,
      ctx->info.channels * sizeof(*pcm));
  ++ctx->emitted;
  return 1;
}

/* Streaming input: a block of native decisions per channel. */
#define BLOCK 512u
/* Doubles before the kernels' scratch in ctx->span: decisions, stage
 * histories, and one channel's outputs (D is 8 or more). */
#define SPAN_WORDS (LSX_DSD_CASCADE_SPAN / 64 + 8)
#define SPAN_HISTORY (MAX_TAPS + 7)
#define SPAN_HISTORIES (LSX_DSD_CASCADE_STAGES * SPAN_HISTORY)
#define SPAN_EXTRA (SPAN_WORDS + SPAN_HISTORIES + LSX_DSD_CASCADE_SPAN / 8)
typedef struct {
  const sox_sample_t *bits;            /* interleaved from frame 0, or */
  const sox_dsd_packed_block_t *packed; /* from frame start */
  size_t start;
} native_span;

/* Decisions [at, at + n) of channel c, chronological from bit 0; n <= BLOCK.
 * Unused bits of the last word are zero. Returns the number of valid frames
 * before the first invalid expanded sample. */
static size_t load_words(const native_span *in, unsigned channels, unsigned c,
    size_t at, size_t n, uint64_t *words)
{
  size_t i;
  memset(words, 0, (n + 63) / 64 * sizeof(*words));
  if (in->packed) {
    const sox_dsd_packed_block_t *b = in->packed;
    const size_t bit = b->bit_offset + in->start + at;
    if (!(bit & 7u)) {
      const uint8_t *p = b->data + c * b->channel_stride + bit / 8 * b->byte_stride;
      const int msb = b->bit_order == SOX_DSD_PACKED_MSB;
      i = 0;
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
      if (b->byte_stride == 1) for (; i + 64 <= n; i += 64, p += 8) {
        uint64_t v;
        memcpy(&v, p, 8);
        words[i / 64] = msb ? lsx_dsd_reverse_bytes(v) : v;
      }
#endif
      for (; i < n; i += 8, p += b->byte_stride)
        words[i / 64] |= (uint64_t)(msb ? lsx_dsd_reverse_byte(*p) : *p) << (i % 64);
      if (n % 64) words[n / 64] &= (UINT64_C(1) << (n % 64)) - 1u;
    } else for (i = 0; i < n; i += 8)
      words[i / 64] |= (uint64_t)lsx_dsd_reverse_byte(lsx_dsd_packed_slice(b,
          in->start + at + i, c, n - i < 8 ? (unsigned)(n - i) : 8u)) << (i % 64);
    return n;
  }
  {
    const sox_sample_t *s = in->bits + at * channels + c;
    uint32_t bad = 0;
    for (i = 0; i < n; ++i, s += channels) {
      /* +/-SOX_SAMPLE_MAX: +MAX has a clear sign bit. */
      const uint32_t v = (uint32_t)*s, sign = v >> 31;
      bad |= ((v ^ (0u - sign)) + sign) ^ (uint32_t)SOX_SAMPLE_MAX;
      words[i / 64] |= (uint64_t)(sign ^ 1u) << (i % 64);
    }
    if (!bad) return n;
    for (i = 0; i < n; ++i) {
      const sox_sample_t v = in->bits[(at + i) * channels + c];
      if (v != SOX_SAMPLE_MAX && v != -SOX_SAMPLE_MAX) break;
    }
    return i;
  }
}

static void expand_words(const uint64_t *words, size_t n, double *x)
{
#define P 1.0
#define M -1.0
  static const double level[16][4] = {
    {M,M,M,M},{P,M,M,M},{M,P,M,M},{P,P,M,M},{M,M,P,M},{P,M,P,M},{M,P,P,M},{P,P,P,M},
    {M,M,M,P},{P,M,M,P},{M,P,M,P},{P,P,M,P},{M,M,P,P},{P,M,P,P},{M,P,P,P},{P,P,P,P}};
#undef P
#undef M
  size_t i;
  for (i = 0; i + 4 <= n; i += 4)
    memcpy(x + i, level[words[i / 64] >> (i % 64) & 15u], sizeof(level[0]));
  if (i < n) memcpy(x + i, level[words[i / 64] >> (i % 64) & 15u], (n - i) * sizeof(*x));
}

/* Append n decisions of channel c to its history ring. The caller advances
 * the common position once every channel is stored. */
static void hist_append(lsx_dsd_reconstruction *ctx, unsigned c,
    const uint64_t *words, size_t n)
{
  const uint64_t total = ctx->hist_bits >> 6;
  uint64_t *h = ctx->hist + (size_t)c * ctx->hist_words, w = ctx->acc_word;
  uint64_t a = ctx->acc[c];
  const unsigned at = ctx->acc_n;
  size_t i;
  for (i = 0; i < n; i += 64) {
    const unsigned take = n - i < 64 ? (unsigned)(n - i) : 64u;
    a |= words[i / 64] << at;
    if (at + take < 64) break;
    h[w] = a;
    if (++w == total) w = 0;
    a = at ? words[i / 64] >> (64 - at) : 0;
  }
  ctx->acc[c] = a;
}

/* The first odd or even input of a stage that gives an output. */
static size_t first_output(const stage_state *st)
{
  return (size_t)((st->phase - st->samples) & 1u);
}

/* The kernel tier of the long spans. A named FIR kernel limits it. */
static int span_tier(const lsx_dsd_kernel *fir, const char *requested)
{
  const int host = lsx_dsd_cascade_select(lsx_dsd_coeff_halfband);
  if (!requested) requested = getenv("SOX_DSD_KERNEL_FIR");
  if (!requested) requested = getenv("LSX_DSD_FIR_KERNEL");
  if (!requested || !*requested || !strcmp(requested, "auto")) return host;
  if (fir->required_features & LSX_DSD_CPU_AVX512F) return host;
  if (fir->required_features & LSX_DSD_CPU_AVX2) return host > 2 ? 2 : host;
  return 0;
}

static void plan_spans(lsx_dsd_reconstruction *ctx, const char *requested)
{
  const unsigned need = ctx->fir->required_features;
  unsigned j;
  ctx->plan.tier = ctx->direct ? span_tier(ctx->fir, requested) : 0;
  ctx->plan.stages = ctx->info.stages;
  ctx->plan.single = ctx->direct;
  ctx->plan.sums = need & LSX_DSD_CPU_AVX512F ? 8 : need & (LSX_DSD_CPU_AVX2 | LSX_DSD_CPU_AVX1) ? 4 :
      need & LSX_DSD_CPU_SSE2 ? 2 : 1;
  for (j = 0; j < ctx->info.stages; ++j) {
    ctx->plan.stage[j].h = ctx->stages[j].h;
    ctx->plan.stage[j].taps = (unsigned)ctx->stages[j].taps;
  }
}

/* Decisions that a long span may take: 0 if none is possible. */
static size_t span_size(lsx_dsd_reconstruction *ctx, size_t avail, size_t room)
{
  size_t unit, n = LSX_DSD_CASCADE_SPAN;
  if (!ctx->plan.tier || ctx->span_refused || ctx->raw_outputs < ctx->info.discard_frames ||
      ctx->real_frames < ctx->stages[0].taps) return 0;
  unit = lsx_dsd_cascade_unit(&ctx->plan);
  if (n > avail) n = avail;
  if (n / ctx->info.factor > room) n = room * ctx->info.factor;
  n -= n % unit;
  if (n && !ctx->span) {
    const size_t bytes = (lsx_dsd_cascade_work(&ctx->plan) + SPAN_EXTRA) * sizeof(double);
    if (!lsx_dsd_memory_fits(bytes + LSX_DSD_ALIGN) ||
        !(ctx->span = allocate_aligned(bytes, &ctx->span_raw))) {
      ctx->span_refused = 1;
      return 0;
    }
    ctx->info.allocated_bytes += bytes + LSX_DSD_ALIGN - 1;
  }
  return n;
}

/* n decisions of channel c from words[0] through every stage; words[-1] is
 * overwritten. Writes n / D outputs and leaves the rings as single feeds
 * do, except for the oldest, unread sample of each. */
static void span_run(lsx_dsd_reconstruction *ctx, unsigned c, uint64_t *words, size_t n, double *out)
{
  stage_state *const st = &ctx->stages[(size_t)c * ctx->info.stages];
  double *hist[LSX_DSD_CASCADE_STAGES], *work = ctx->span + SPAN_EXTRA;
  lsx_dsd_cascade_plan plan = ctx->plan;
  uint64_t before = 0;
  unsigned j;
  size_t i;
  for (j = 0; j < ctx->info.stages; ++j) {
    const double *from = st[j].ring + st[j].head + 1;
    plan.stage[j].first = (unsigned)first_output(&st[j]);
    hist[j] = ctx->span + SPAN_WORDS + j * SPAN_HISTORY;
    if (j) memcpy(hist[j], from, (st[j].taps - 1) * sizeof(*from));
    else for (i = 0; i < st[j].taps - 1; ++i)
      before |= (uint64_t)(from[i] > 0) << (64 - (st[j].taps - 1) + i);
  }
  words[-1] = before;
  lsx_dsd_cascade_run(&plan, hist, words, n, out, work);
  for (j = 0; j < ctx->info.stages; ++j) {
    double *ring = st[j].ring;
    const size_t taps = st[j].taps;
    if (j) memcpy(ring + 1, hist[j], (taps - 1) * sizeof(*ring));
    else for (i = 1; i < taps; ++i)
      ring[i] = words[n / 64 - 1] >> (64 - taps + i) & 1u ? 1. : -1.;
    ring[0] = 0.;
    memcpy(ring + taps, ring, taps * sizeof(*ring));
    st[j].head = 0;
    st[j].samples += n >> j;
  }
  ctx->frame[c] = out[n / ctx->info.factor - 1];
}

static void hist_advance(lsx_dsd_reconstruction *ctx, size_t n)
{
  const uint64_t end = ctx->acc_n + n;
  ctx->acc_n = (unsigned)(end & 63u);
  ctx->acc_word = (ctx->acc_word + (end >> 6)) % (ctx->hist_bits >> 6);
}

/* Native decisions up to and including the one that completes the room-th
 * next output of the cascade. */
static size_t cascade_need(const lsx_dsd_reconstruction *ctx, size_t room)
{
  unsigned j = ctx->info.stages;
  while (j--) {
    if (room > BLOCK) return BLOCK;
    room = first_output(&ctx->stages[j]) + 2 * (room - 1) + 1;
  }
  return room;
}

/* n <= BLOCK decisions x of channel c through every stage; x is overwritten
 * with the outputs. The rings afterwards hold what single feeds leave. */
static size_t cascade_run(lsx_dsd_reconstruction *ctx, unsigned c, double *x, size_t n)
{
  const lsx_dsd_fir_single_fn single = ctx->direct;
  double w[MAX_TAPS + BLOCK];
  unsigned j;
  for (j = 0; n && j < ctx->info.stages; ++j) {
    stage_state *st = &ctx->stages[(size_t)c * ctx->info.stages + j];
    const size_t L = st->taps, first = first_output(st);
    const size_t m = n > first ? (n - first + 1) / 2 : 0, keep = n < L ? n : L;
    size_t i, at = (st->head + n - keep) % L;
    memcpy(w, st->ring + st->head + 1, (L - 1) * sizeof(*w));
    memcpy(w + L - 1, x, n * sizeof(*w));
    for (i = n - keep; i < n; ++i) {
      st->ring[at] = st->ring[at + L] = x[i]; /* mirrored halo */
      if (++at == L) at = 0;
    }
    st->head = at;
    st->samples += n;
    if (st->halfband) lsx_dsd_fir_halfband57_run(st->h, w + first, m, x, ctx->avx);
    else for (i = 0; i < m; ++i) x[i] = single(st->h, L, w + first + 2 * i, 0);
    n = m;
  }
  if (n) ctx->frame[c] = x[n - 1];
  return n;
}

/* Decisions that fill every ring: the last stage's oldest sample reaches
 * back 2 G decisions. Whole words. */
static size_t reach(const lsx_dsd_reconstruction *ctx)
{
  return (size_t)((2 * ctx->info.delay_native_frames + 2 * ctx->info.factor + 63) / 64 * 64);
}

/* The rings as the last accepted decisions leave them. */
static void rebuild(lsx_dsd_reconstruction *ctx)
{
  const size_t back = reach(ctx);
  uint64_t first = ctx->real_frames - back, inputs = ctx->pre_len + first, at;
  double x[BLOCK];
  unsigned c, j;
  size_t i, n;
  if (!ctx->stale) return;
  ctx->stale = 0;
  hist_flush(ctx);
  for (c = 0; c < ctx->info.channels; ++c) {
    stage_state *st = &ctx->stages[(size_t)c * ctx->info.stages];
    uint64_t count = inputs;
    for (j = 0; j < ctx->info.stages; ++j) {
      st[j].samples = count;
      count = (count + 1 - st[j].phase) / 2;
    }
    for (at = 0; at < back; at += n) {
      n = back - at < BLOCK ? (size_t)(back - at) : BLOCK;
      for (i = 0; i < n; ++i) x[i] = hist_bit(ctx, c, first + at + i) ? 1. : -1.;
      cascade_run(ctx, c, x, n);
    }
  }
}

/* Take outputs computed ahead for decisions from frame f of the packed
 * block, at most avail of them and room outputs. Returns the decisions. */
static size_t take_ahead(lsx_dsd_reconstruction *ctx, const native_span *in, size_t at,
    size_t avail, size_t room, double *pcm, size_t *made)
{
  const size_t f = in->start + at, D = ctx->info.factor;
  size_t done = 0, n, last = 0, o, k;
  unsigned c, j;
  if (!ctx->ahead || f < ctx->ahead_from || f >= ctx->ahead_to || !room ||
      ctx->raw_outputs < ctx->info.discard_frames || ctx->real_frames < reach(ctx)) return 0;
  for (j = 0; j < ctx->info.stages; ++j) last |= (size_t)ctx->info.phases[j] << j;
  /* output o is complete with frame last + o * D */
  n = ctx->ahead_to - f;
  if (n > avail) n = avail;
  o = f <= last ? 0 : (f - last + D - 1) / D;
  k = last + (o + room - 1) * D + 1; /* frames that give room outputs */
  if (k - f < n) n = k - f;
  *made = f + n <= last ? 0 : (f + n - last + D - 1) / D - o;
  while (done < n) {
    uint64_t words[BLOCK / 64];
    const size_t m = n - done < BLOCK ? n - done : BLOCK;
    for (c = 0; c < ctx->info.channels; ++c) {
      load_words(in, ctx->info.channels, c, at + done, m, words);
      hist_append(ctx, c, words, m);
    }
    hist_advance(ctx, m);
    done += m;
  }
  memcpy(pcm, ctx->ahead + o, *made * sizeof(*pcm)); /* one channel */
  ctx->stale = 1;
  return n;
}

/* The next block is computed ahead (single-channel contexts). NULL: no. */
void lsx_dsd_reconstruction_ahead(lsx_dsd_reconstruction *ctx, const double *out,
    size_t from, size_t to)
{
  ctx->ahead = ctx->info.channels == 1 ? out : NULL;
  ctx->ahead_from = from;
  ctx->ahead_to = to;
}

/* Ahead spans: frames per output, least length, frames needed before one,
 * and doubles of 64-byte aligned scratch. 0 if the tier has no kernels. */
int lsx_dsd_reconstruction_ahead_shape(const lsx_dsd_reconstruction *ctx,
    size_t *factor, size_t *unit, size_t *before, size_t *scratch)
{
  if (!ctx->plan.tier) return 0;
  *factor = ctx->info.factor;
  *unit = lsx_dsd_cascade_unit(&ctx->plan);
  *before = (reach(ctx) + *unit - 1) / *unit * *unit;
  *scratch = SPAN_EXTRA + lsx_dsd_cascade_work(&ctx->plan);
  return *factor == (size_t)1 << ctx->plan.stages && *before + 64 <= ctx->hist_bits;
}

/* Outputs of n decisions, MSB-first bytes, that start a multiple of the
 * factor after the stream's start; before + 8 bytes come before them. Reads
 * only constant members, so any number of threads may run this. */
void lsx_dsd_reconstruction_ahead_run(const lsx_dsd_reconstruction *ctx,
    const uint8_t *bytes, size_t n, double *out, double *scratch)
{
  lsx_dsd_cascade_plan plan = ctx->plan;
  const size_t unit = lsx_dsd_cascade_unit(&plan), D = ctx->info.factor;
  const size_t span = LSX_DSD_CASCADE_SPAN / unit * unit;
  size_t before = (reach(ctx) + unit - 1) / unit * unit, left = before + n, m;
  double *hist[LSX_DSD_CASCADE_STAGES], *drop = scratch + SPAN_WORDS + SPAN_HISTORIES;
  uint64_t *words = (uint64_t *)(void *)scratch;
  unsigned j;
  bytes -= before / 8 + 8;
  for (j = 0; j < plan.stages; ++j) {
    plan.stage[j].first = ctx->info.phases[j];
    hist[j] = scratch + SPAN_WORDS + j * SPAN_HISTORY;
    memset(hist[j], 0, SPAN_HISTORY * sizeof(double));
  }
  for (; left; left -= m, bytes += m / 8) {
    size_t i;
    m = left < span ? left : span;
    if (before && m > before) m = before;
    for (i = 0; i <= m / 64; ++i) {
      uint64_t v;
      memcpy(&v, bytes + 8 * i, 8);
      words[i] = lsx_dsd_reverse_bytes(v);
    }
    lsx_dsd_cascade_run(&plan, hist, words + 1, m, before ? drop : out, scratch + SPAN_EXTRA);
    if (before) before -= m;
    else out += m / D;
  }
}

/* Feed [*consumed, avail) until limit outputs exist, with the history. A
 * frame that has an invalid sample in any channel stops the stream there. */
static sox_dsd_status_t stream_native(lsx_dsd_reconstruction *ctx,
    const native_span *in, size_t avail, size_t *consumed, double *pcm,
    size_t *produced, size_t limit)
{
  const unsigned channels = ctx->info.channels;
  while (*consumed < avail && *produced < limit) {
    const uint64_t drop = ctx->raw_outputs < ctx->info.discard_frames ?
        ctx->info.discard_frames - ctx->raw_outputs : 0;
    uint64_t words[BLOCK / 64];
    double x[BLOCK];
    size_t n = avail - *consumed, room = limit - *produced, valid, made = 0, i;
    unsigned c;
    if (ctx->ahead && in->packed &&
        (n = take_ahead(ctx, in, *consumed, n, room, pcm + *produced, &made)) != 0) {
      ctx->raw_outputs += made;
      ctx->emitted += made;
      *produced += made;
      *consumed += n;
      ctx->real_frames += n;
      continue;
    }
    n = avail - *consumed;
    rebuild(ctx);
    if ((n = span_size(ctx, n, room)) != 0) {
      uint64_t *w = (uint64_t *)(void *)ctx->span + 1;
      made = n / ctx->info.factor;
      if (!in->packed) for (c = 0; c < channels && n; ++c)
        if (load_words(in, channels, c, *consumed, n, w) < n) n = 0;
      for (c = 0; c < channels && n; ++c) {
        double *to = pcm + *produced * channels;
        load_words(in, channels, c, *consumed, n, w);
        hist_append(ctx, c, w, n);
        if (channels == 1) {span_run(ctx, c, w, n, to); break;}
        {
          double *y = ctx->span + SPAN_WORDS + SPAN_HISTORIES;
          span_run(ctx, c, w, n, y);
          for (i = 0; i < made; ++i) to[i * channels + c] = y[i];
        }
      }
      if (n) {
        hist_advance(ctx, n);
        ctx->raw_outputs += made;
        ctx->emitted += made;
        *produced += made;
        *consumed += n;
        ctx->real_frames += n;
        continue;
      } /* else an invalid sample is near: find it below */
      made = 0;
    }
    n = avail - *consumed;
    room = drop > BLOCK || room > BLOCK ? BLOCK + 1 : room + (size_t)drop;
    if (n > BLOCK) n = BLOCK;
    if (room <= BLOCK && (i = cascade_need(ctx, room)) < n) n = i;
    valid = n;
    if (!in->packed) for (c = 0; c < channels; ++c)
      if ((i = load_words(in, channels, c, *consumed, valid, words)) < valid) valid = i;
    if (!valid) return ctx->error = SOX_DSD_BAD_ARGUMENT;
    for (c = 0; c < channels; ++c) {
      if (in->packed || channels > 1 || valid < n)
        load_words(in, channels, c, *consumed, valid, words);
      hist_append(ctx, c, words, valid);
      expand_words(words, valid, x);
      made = cascade_run(ctx, c, x, valid);
      for (i = (size_t)(drop < made ? drop : made); i < made; ++i)
        pcm[(*produced + i - (size_t)drop) * channels + c] = x[i];
    }
    hist_advance(ctx, valid);
    ctx->raw_outputs += made;
    if (made > drop) {
      *produced += made - (size_t)drop;
      ctx->emitted += made - drop;
    }
    *consumed += valid;
    ctx->real_frames += valid;
  }
  return SOX_DSD_OK;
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
  {
    const native_span in = {bits, NULL, 0};
    if (stream_native(ctx, &in, avail, &consumed, pcm, &produced, limit) != SOX_DSD_OK) {
      *input_frames = consumed; *output_frames = produced;
      return ctx->error;
    }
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
  {
    const native_span in = {NULL, b, start};
    if (stream_native(ctx, &in, avail, &consumed, pcm, &produced, limit) != SOX_DSD_OK) return ctx->error;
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
    rebuild(ctx);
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
  {
    const edge_feed feed = select_feed(ctx);
    if (!feed) return SOX_DSD_UNSUPPORTED;
    while (produced < capacity && ctx->emitted < ctx->wanted)
      produced += accept_padding(ctx, feed, pcm, produced);
  }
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
  if (!a || !b || !same_configuration(a, b) || a->error || b->error || a->stale || b->stale ||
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
    lsx_dsd_reconstruction *src)
{
  size_t i, n;
  if (src) rebuild(src);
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
  lsx_dsd_free(ctx->span_raw);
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
