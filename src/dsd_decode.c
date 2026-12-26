/* P06: bounded scalar cascade of factor-two FIR decimators.
 *
 * Each ring has a mirrored halo: a write to p and p+L makes the L oldest-
 * to-newest samples contiguous at ring+p+1, including wrap.  No block memmove
 * or file-sized allocation is needed.  The native index selected by the stage
 * phases is G mod D; discard G / D causal outputs and the first returned
 * intermediate sample is centered at native time zero.  At EOF, append only
 * filter support to the first stage until ceil(N/D) centered samples exist.
 * Numeric zero remains the default outside the stream. A verified balanced
 * eight-bit idle cycle at an endpoint is continued with its exact phase.
 * Rounding mode is inherited.  No modification to the caller FP environment.
 */
#include "dsd_decode.h"
#include "dsd_packed.h"
#include "dsd_coeffs.h"
#include "dsd_coeffs_112.h"
#include "dsd_coeffs_lut.h"
#include "dsd_kernels.h"
#include <float.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define LSX_DSD_MAX_STAGES 8
#define LSX_DSD_ALIGN 64
#define LSX_DSD_EDGE_BITS 64u

/* lut tier geometry. A pass ingests at most LSX_DSD_LUT_BLOCK packed bytes
 * per channel, so it yields at most LSX_DSD_LUT_BLOCK+1 composite outputs.
 * LSX_DSD_LUT_KEEP bytes of history exceed the composite span of
 * (LSX_DSD_LUT_TAPS-1)/8+2 bytes. Only the bit store and the filter
 * histories are per channel; the tables are immutable generated data. */
#define LSX_DSD_LUT_BLOCK 1024
#define LSX_DSD_LUT_KEEP 64
#define LSX_DSD_LUT_SPAN (LSX_DSD_LUT_KEEP + LSX_DSD_LUT_BLOCK + 8)
#define LSX_DSD_LUT_WORK (LSX_DSD_LUT_BLOCK + 8)
#define LSX_DSD_LUT_TABLE_LAST (LSX_DSD_LUT_TABLE_FIRST + LSX_DSD_LUT_TABLE_COUNT - 1)

typedef struct {
  const double *h;
  size_t taps;
  unsigned phase, halfband;
  uint64_t n;        /* inputs accepted by this stage */
  double *history;   /* the last taps-1 inputs */
} lut_stage;

/* The lut tier runs on a virtual stream: off frames of edge continuation
 * (the cascade's complete warm-up support, a whole number of D frames), then
 * the native frames, then the continuation after the last one. Virtual and
 * native indexes therefore share their phase modulo D, and composite output
 * c of the folded stages 0..2 completes at virtual index next = (G mod 8) +
 * 8c, exactly where the cascade's stage 2 emits it. The bit store is per
 * channel, chronological and LSB-first: virtual index q >= off is bit q&7 of
 * stream byte q>>3, held at bytes[q/8 - base]. The first LSX_DSD_EDGE_BITS
 * native decisions are held (ctx->edge) until the start continuation is
 * known; then the continuation and the held decisions are ingested. */
typedef struct lsx_dsd_lut {
  unsigned tails;
  const lsx_dsd_kernel *block;   /* tail block FIR; lanes keep scalar order */
  uint64_t pos, next, base;      /* virtual frames ingested, next composite, byte base */
  uint64_t off;                  /* virtual index of native frame 0 */
  uint64_t skip;                 /* raw outputs never emitted: off / D + G / D */
  uint64_t held;                 /* decisions held at the start */
  unsigned holding;              /* start continuation not yet known */
  uint8_t *bytes;                /* channels x LSX_DSD_LUT_SPAN */
  lut_stage *stage;              /* channels x tails */
  double *work;                  /* 3 x LSX_DSD_LUT_WORK composite/tail outputs */
  double *scratch;               /* longest history + LSX_DSD_LUT_WORK */
  uint8_t *cycle;                /* channels: start idle cycle (bit 7 oldest), or 0 */
  uint64_t *held_bits;           /* channels: held decision i is bit i */
  void *raw;
  size_t allocated;
} lsx_dsd_lut;

/* Source of a lut pass: interleaved expanded samples, a packed block, or
 * per-channel LSB-first decision words (the held start decisions). */
typedef struct {
  const sox_sample_t *bits;
  const sox_dsd_packed_block_t *packed;
  size_t start;
  const uint64_t *words;
  size_t stride;                 /* words per channel */
} lut_source;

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
  lsx_dsd_lut *lut;    /* non-NULL only for the lut tier */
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
  allocation = calloc(1, bytes + LSX_DSD_ALIGN - 1);
  if (!allocation) return NULL;
  start = (uintptr_t)allocation;
  aligned = (start + LSX_DSD_ALIGN - 1) & ~(uintptr_t)(LSX_DSD_ALIGN - 1);
  *raw = allocation;
  return (double *)aligned;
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

/* The end continuation, k native frames after the last one, once finish
 * has started: edge[c] then holds the recognized trailing idle cycle (its
 * phase continues from the end), or zero for numeric zero. */
static double edge_tail_value(const lsx_dsd_reconstruction *ctx, unsigned c,
                              uint64_t k)
{
  if (!ctx->edge[c]) return 0.0;
  return (ctx->edge[c] >> (7u - (k & 7u))) & 1u ? 1.0 : -1.0;
}

/* ------------------------------------------------------------------------
 * lut tier.
 *
 * Stages 0..2 of every profile are the same 57-tap half-band. Their exact
 * composite (dsd_coeffs_lut.h) is applied to packed bits: for a fixed output
 * phase r = G mod 8, table t maps the byte t positions before the output's
 * byte to the signed sum of its eight coefficients, so one composite output
 * costs one table read per nonzero table. Windows that reach before the
 * first native frame or past the last one are evaluated directly, with the
 * same edge continuation as the cascade (see lsx_dsd_lut). Stages
 * 3..J-1 are the unchanged banks, run as stride-two block decimators whose
 * lanes repeat the scalar reference order exactly. Only the summation order
 * inside the folded stages differs from the cascade.
 * ------------------------------------------------------------------------ */

static size_t lut_round(size_t bytes)
{
  return (bytes + LSX_DSD_ALIGN - 1) & ~(size_t)(LSX_DSD_ALIGN - 1);
}

/* Tail block kernels are lane-for-lane identical to the scalar reference,
 * so the widest conventional tier is a speed choice, not an output choice.
 * Builds with excess precision keep the scalar kernel for that reason. */
static const lsx_dsd_kernel *lut_tail_kernel(void)
{
#if !defined(__i386__) && FLT_EVAL_METHOD == 0
  static const char *const order[] = {"avx2", "avx1", "sse2"};
  size_t i;
  for (i = 0; i < sizeof(order) / sizeof(order[0]); ++i) {
    const lsx_dsd_kernel *k = NULL;
    if (!lsx_dsd_kernel_select(LSX_DSD_FIR, order[i], &k) && k) return k;
  }
#endif
  return &lsx_dsd_kernel_scalar;
}

static void lut_destroy(lsx_dsd_lut *lut)
{
  if (!lut) return;
  free(lut->raw);
  free(lut);
}

/* off is the virtual index of native frame 0 (a multiple of D, which is a
 * multiple of eight); skip counts the raw outputs before the first one
 * centered at native time zero. */
static lsx_dsd_lut *lut_create(uint64_t G, unsigned depth, const double *last,
    size_t last_taps, unsigned channels, uint64_t off, uint64_t skip)
{
  lsx_dsd_lut *lut;
  size_t o_bytes, o_stage, o_hist, o_work, o_scratch, o_cycle, o_held, total,
      history = 0;
  unsigned j, c, tails;
  char *base;
  double *hist;
  if (depth <= LSX_DSD_LUT_FOLDED_STAGES || depth > LSX_DSD_MAX_STAGES ||
      !channels || (G & 7u) != LSX_DSD_LUT_PHASE || off % 8u) return NULL;
  tails = depth - LSX_DSD_LUT_FOLDED_STAGES;
  for (j = 0; j < tails; ++j)
    history += (j + 1 == tails ? last_taps : 57) - 1;
  if (channels > SIZE_MAX / 4 / (LSX_DSD_LUT_SPAN + tails * sizeof(lut_stage) +
                                 history * sizeof(double)))
    return NULL;
  o_bytes = 0;
  o_stage = lut_round(o_bytes + (size_t)channels * LSX_DSD_LUT_SPAN);
  o_hist = lut_round(o_stage + (size_t)channels * tails * sizeof(lut_stage));
  o_work = lut_round(o_hist + (size_t)channels * history * sizeof(double));
  o_scratch = lut_round(o_work + 3 * (size_t)LSX_DSD_LUT_WORK * sizeof(double));
  o_cycle = lut_round(o_scratch + (last_taps - 1 + LSX_DSD_LUT_WORK) * sizeof(double));
  o_held = lut_round(o_cycle + (size_t)channels);
  total = o_held + (size_t)channels * sizeof(uint64_t);
  lut = calloc(1, sizeof(*lut));
  if (!lut) return NULL;
  base = (char *)allocate_aligned(total, &lut->raw);
  if (!base) { free(lut); return NULL; }
  lut->allocated = sizeof(*lut) + total + LSX_DSD_ALIGN - 1;
  lut->bytes = (uint8_t *)(base + o_bytes);
  lut->stage = (lut_stage *)(void *)(base + o_stage);
  lut->work = (double *)(void *)(base + o_work);
  lut->scratch = (double *)(void *)(base + o_scratch);
  lut->cycle = (uint8_t *)(base + o_cycle);
  lut->held_bits = (uint64_t *)(void *)(base + o_held);
  lut->tails = tails;
  lut->next = LSX_DSD_LUT_PHASE;
  lut->off = off;
  lut->base = off >> 3;
  lut->skip = skip;
  lut->holding = 1;
  lut->block = lut_tail_kernel();
  hist = (double *)(void *)(base + o_hist);
  for (c = 0; c < channels; ++c)
    for (j = 0; j < tails; ++j) {
      lut_stage *st = &lut->stage[(size_t)c * tails + j];
      const unsigned stage = LSX_DSD_LUT_FOLDED_STAGES + j;
      st->h = j + 1 == tails ? last : lsx_dsd_coeff_halfband;
      st->taps = j + 1 == tails ? last_taps : 57;
      st->halfband = j + 1 != tails;
      st->phase = (unsigned)((G >> stage) & 1u);
      st->history = hist;
      hist += st->taps - 1;
    }
  return lut;
}

static uint8_t lut_reverse8(uint8_t x)
{
  x = (uint8_t)((x >> 4) | (x << 4));
  x = (uint8_t)(((x & 0xccu) >> 2) | ((x & 0x33u) << 2));
  return (uint8_t)(((x & 0xaau) >> 1) | ((x & 0x55u) << 1));
}

/* Drop stored bytes that no future composite window can reach. */
static void lut_compact(lsx_dsd_lut *lut, unsigned channels)
{
  const uint64_t span = LSX_DSD_LUT_TAPS - 1;
  uint64_t k1 = (lut->next >> 3) >= LSX_DSD_LUT_TABLE_LAST ?
      (lut->next >> 3) - LSX_DSD_LUT_TABLE_LAST : 0;
  uint64_t k2 = lut->next >= span ? (lut->next - span) >> 3 : 0;
  uint64_t keep = k1 < k2 ? k1 : k2;
  size_t used, shift;
  unsigned c;
  if (keep > (lut->pos >> 3)) keep = lut->pos >> 3;
  if (keep <= lut->base) return;
  used = (size_t)(((lut->pos + 7) >> 3) - lut->base);
  shift = (size_t)(keep - lut->base);
  for (c = 0; c < channels; ++c) {
    uint8_t *b = lut->bytes + (size_t)c * LSX_DSD_LUT_SPAN;
    memmove(b, b + shift, used - shift);
  }
  lut->base = keep;
}

/* Append canonical expanded bits, one channel of an interleaved block.
 * Returns the number of leading frames that are canonical +/-MAX values;
 * nothing at or after the first other value is ever used as audio. */
#define LUT_CANONICAL(x) ((x) == SOX_SAMPLE_MAX || (x) == -SOX_SAMPLE_MAX)
static size_t lut_append_expanded(lsx_dsd_lut *lut, unsigned c,
    const sox_sample_t *src, size_t stride, size_t frames)
{
  uint8_t *dst = lut->bytes + (size_t)c * LSX_DSD_LUT_SPAN;
  size_t byte = (size_t)((lut->pos >> 3) - lut->base), i = 0;
  unsigned bit = (unsigned)(lut->pos & 7u);
  unsigned acc = bit ? dst[byte] & ((1u << bit) - 1u) : 0u;
  for (; i < frames && bit; ++i) {
    const sox_sample_t x = src[i * stride];
    if (!LUT_CANONICAL(x)) goto stop;
    acc |= (unsigned)(x == SOX_SAMPLE_MAX) << bit;
    if (++bit == 8) { dst[byte++] = (uint8_t)acc; acc = 0; bit = 0; }
  }
  for (; frames - i >= 8; i += 8) {
    const sox_sample_t *p = src + i * stride;
    unsigned v = 0, bad = 0, k;
    for (k = 0; k < 8; ++k) {
      const sox_sample_t x = p[k * stride];
      v |= (unsigned)(x == SOX_SAMPLE_MAX) << k;
      bad |= (unsigned)!LUT_CANONICAL(x);
    }
    if (bad) break;   /* the frame-by-frame loop locates it */
    dst[byte++] = (uint8_t)v;
  }
  for (; i < frames; ++i) {
    const sox_sample_t x = src[i * stride];
    if (!LUT_CANONICAL(x)) break;
    acc |= (unsigned)(x == SOX_SAMPLE_MAX) << bit;
    if (++bit == 8) { dst[byte++] = (uint8_t)acc; acc = 0; bit = 0; }
  }
stop:
  if (bit) dst[byte] = (uint8_t)acc;
  return i;
}
#undef LUT_CANONICAL

/* Append one channel of a validated packed descriptor, from any source bit
 * offset and either bit order, to the chronological LSB-first store. */
static void lut_append_packed(lsx_dsd_lut *lut, unsigned c,
    const sox_dsd_packed_block_t *b, size_t start, size_t frames)
{
  uint8_t *dst = lut->bytes + (size_t)c * LSX_DSD_LUT_SPAN;
  const uint8_t *src = b->data + (size_t)c * b->channel_stride;
  const size_t stride = b->byte_stride;
  const int msb = b->bit_order == SOX_DSD_PACKED_MSB;
  size_t sbit = (size_t)b->bit_offset + start, byte, i = 0;
  unsigned bit = (unsigned)(lut->pos & 7u), acc;
#define LUT_SRC(k) (msb ? lut_reverse8(src[(k) * stride]) : src[(k) * stride])
  byte = (size_t)((lut->pos >> 3) - lut->base);
  acc = bit ? dst[byte] & ((1u << bit) - 1u) : 0u;
  for (; i < frames && bit; ++i, ++sbit) {
    acc |= ((unsigned)(LUT_SRC(sbit >> 3) >> (sbit & 7)) & 1u) << bit;
    if (++bit == 8) { dst[byte++] = (uint8_t)acc; acc = 0; bit = 0; }
  }
  if (!bit && frames - i >= 8) {
    size_t k = sbit >> 3;
    unsigned o = (unsigned)(sbit & 7);
    if (!o)
      for (; frames - i >= 8; i += 8, ++k) dst[byte++] = LUT_SRC(k);
    else  /* frame i+7 lies in source byte k+1, so that read is in range */
      for (; frames - i >= 8; i += 8, ++k)
        dst[byte++] = (uint8_t)((LUT_SRC(k) >> o) | (LUT_SRC(k + 1) << (8 - o)));
    sbit = k * 8 + o;
  }
  for (; i < frames; ++i, ++sbit) {
    acc |= ((unsigned)(LUT_SRC(sbit >> 3) >> (sbit & 7)) & 1u) << bit;
    if (++bit == 8) { dst[byte++] = (uint8_t)acc; acc = 0; bit = 0; }
  }
  if (bit) dst[byte] = (uint8_t)acc;
#undef LUT_SRC
}

/* Append decisions [first, first + frames) of one channel's LSB-first
 * decision words (decision i is bit i&63 of words[i>>6]). */
static void lut_append_words(lsx_dsd_lut *lut, unsigned c,
    const uint64_t *words, uint64_t first, size_t frames)
{
  uint8_t *dst = lut->bytes + (size_t)c * LSX_DSD_LUT_SPAN;
  size_t byte = (size_t)((lut->pos >> 3) - lut->base), i;
  unsigned bit = (unsigned)(lut->pos & 7u);
  unsigned acc = bit ? dst[byte] & ((1u << bit) - 1u) : 0u;
  for (i = 0; i < frames; ++i) {
    const uint64_t q = first + i;
    acc |= (unsigned)((words[q >> 6] >> (q & 63u)) & 1u) << bit;
    if (++bit == 8) { dst[byte++] = (uint8_t)acc; acc = 0; bit = 0; }
  }
  if (bit) dst[byte] = (uint8_t)acc;
}

/* Direct composite, for windows that reach an edge: virtual indexes before
 * off take the start continuation, those at or after end (once finish has
 * started) the end continuation, and stored bits lie in between. Numeric
 * zero before virtual index 0 and wherever a continuation is zero; such
 * terms are skipped, so a zero continuation reproduces the former finite
 * operator exactly. */
static double lut_direct(const lsx_dsd_reconstruction *ctx, unsigned c,
    uint64_t s, uint64_t end)
{
  const lsx_dsd_lut *lut = ctx->lut;
  const double *h = lsx_dsd_coeff_lut_composite;
  const uint8_t *b = lut->bytes + (size_t)c * LSX_DSD_LUT_SPAN;
  const unsigned cycle = lut->cycle[c];
  double y = 0.0;
  size_t k;
  for (k = 0; k < LSX_DSD_LUT_TAPS; ++k) {
    uint64_t q;
    double x;
    if (h[k] == 0.0 || s < k) continue;
    q = s - k;
    if (q < lut->off) /* off is a multiple of eight: phase q mod 8 */
      x = !cycle ? 0.0 : (cycle >> (7u - (unsigned)(q & 7u))) & 1u ? 1.0 : -1.0;
    else if (q >= end)
      x = ctx->finish_started ? edge_tail_value(ctx, c, q - end) : 0.0;
    else {
      y += ((b[(size_t)((q >> 3) - lut->base)] >> (q & 7)) & 1u) ? h[k] : -h[k];
      continue;
    }
    if (x != 0.0) y += h[k] * x;
  }
  return y;
}

/* Table evaluation for the byte holding output index s: row i serves the
 * byte LSX_DSD_LUT_TABLE_FIRST+i positions earlier. Four fixed partial sums
 * by row index modulo four, combined pairwise: deterministic. */
static double lut_tables(const uint8_t *p)
{
  const double (*const T)[256] = lsx_dsd_lut_tables;
  const uint8_t *q = p - LSX_DSD_LUT_TABLE_FIRST;
  double a0 = 0.0, a1 = 0.0, a2 = 0.0, a3 = 0.0;
  unsigned i = 0;
  for (; i + 4 <= LSX_DSD_LUT_TABLE_COUNT; i += 4) {
    a0 += T[i][q[-(ptrdiff_t)i]];
    a1 += T[i + 1][q[-(ptrdiff_t)i - 1]];
    a2 += T[i + 2][q[-(ptrdiff_t)i - 2]];
    a3 += T[i + 3][q[-(ptrdiff_t)i - 3]];
  }
  if (i < LSX_DSD_LUT_TABLE_COUNT) a0 += T[i][q[-(ptrdiff_t)i]];
  if (i + 1 < LSX_DSD_LUT_TABLE_COUNT) a1 += T[i + 1][q[-(ptrdiff_t)i - 1]];
  if (i + 2 < LSX_DSD_LUT_TABLE_COUNT) a2 += T[i + 2][q[-(ptrdiff_t)i - 2]];
  return (a0 + a1) + (a2 + a3);
}

/* Run n composite outputs of one channel through stages 3..J-1. Each
 * stage assembles history and input in the shared scratch, decimates, and
 * keeps the newest taps-1 inputs as its history. */
static size_t lut_tails(lsx_dsd_lut *lut, unsigned c, const double *in,
    size_t n, const double **result)
{
  double *ping = lut->work + LSX_DSD_LUT_WORK, *pong = ping + LSX_DSD_LUT_WORK;
  double *x = lut->scratch;
  unsigned j;
  for (j = 0; j < lut->tails; ++j) {
    lut_stage *st = &lut->stage[(size_t)c * lut->tails + j];
    const size_t history = st->taps - 1;
    const size_t first = (size_t)((st->phase ^ (unsigned)(st->n & 1u)) & 1u);
    const size_t made = n > first ? (n - first + 1) / 2 : 0;
    double *out = (j & 1u) ? pong : ping;
    memcpy(x, st->history, history * sizeof(*x));
    memcpy(x + history, in, n * sizeof(*x));
    if (made)
      lut->block->fir_block(st->h, st->taps, x + first, made, 2,
                            (int)st->halfband, out);
    st->n += n;
    memcpy(st->history, x + n, history * sizeof(*x));
    in = out;
    n = made;
  }
  *result = in;
  return n;
}

/* Ingest up to `frames` frames of src, from its frame `at`, and emit their
 * completed outputs. src NULL: frames before virtual index off, which only
 * advance the clock (the store starts at off). Returns the frames accepted:
 * fewer only at a noncanonical expanded value. */
static size_t lut_pass(lsx_dsd_reconstruction *ctx, const lut_source *src,
    size_t at, size_t frames, double *pcm, size_t *produced)
{
  lsx_dsd_lut *lut = ctx->lut;
  const unsigned channels = ctx->info.channels;
  const uint64_t first_table = (lut->off >> 3) + LSX_DSD_LUT_TABLE_LAST;
  uint64_t s, end, skip = 0, raw = ctx->raw_outputs;
  size_t m = 0, made = 0, accepted = frames;
  unsigned c;
  lut_compact(lut, channels);
  if (src)
    for (c = 0; c < channels; ++c) {
      if (src->packed) lut_append_packed(lut, c, src->packed, src->start + at, frames);
      else if (src->words)
        lut_append_words(lut, c, src->words + (size_t)c * src->stride, at, frames);
      else {
        size_t ok = lut_append_expanded(lut, c, src->bits + at * channels + c,
                                        channels, frames);
        if (ok < accepted) accepted = ok;
      }
    }
  end = lut->pos + accepted;
  lut->pos = end;
  for (c = 0; c < channels; ++c) {
    const uint8_t *b = lut->bytes + (size_t)c * LSX_DSD_LUT_SPAN;
    double *comp = lut->work;
    const double *out;
    size_t i;
    m = 0;
    for (s = lut->next; s < end; s += 8) {
      const uint64_t byte = s >> 3;
      comp[m++] = byte >= first_table ?
          lut_tables(b + (size_t)(byte - lut->base)) :
          lut_direct(ctx, c, s, end);
    }
    made = lut_tails(lut, c, comp, m, &out);
    skip = raw >= lut->skip ? 0 : lut->skip - raw;
    if (skip > made) skip = made;
    for (i = (size_t)skip; i < made; ++i)
      pcm[(*produced + i - (size_t)skip) * channels + c] = out[i];
  }
  lut->next += 8 * (uint64_t)m;
  ctx->raw_outputs += made;
  ctx->emitted += made - (size_t)skip;
  *produced += made - (size_t)skip;
  return accepted;
}

/* Frame-exact ingestion of up to avail frames of src (from its frame at):
 * consume exactly through the frame that completes the limit-th further
 * emitted output, as the per-frame cascade does. Returns the frames taken. */
static size_t lut_ingest(lsx_dsd_reconstruction *ctx, const lut_source *src,
    size_t at, size_t avail, size_t limit, double *pcm, size_t *produced,
    int *invalid)
{
  lsx_dsd_lut *lut = ctx->lut;
  const uint64_t D = ctx->info.factor, G = ctx->info.delay_native_frames;
  const uint64_t first = ctx->raw_outputs > lut->skip ? ctx->raw_outputs : lut->skip;
  size_t take = avail, done = 0;
  if (!limit) return 0;
  /* Raw output R completes at virtual index (G mod D) + D*R. */
  if (first <= UINT64_MAX - (limit - 1)) {
    const uint64_t R = first + (limit - 1);
    if (R <= (UINT64_MAX - G % D) / D) {
      const uint64_t done_at = G % D + D * R;
      if (done_at >= lut->pos && done_at - lut->pos < take)
        take = (size_t)(done_at - lut->pos) + 1;
    }
  }
  while (done < take) {
    size_t frames = take - done, accepted;
    if (frames > (size_t)LSX_DSD_LUT_BLOCK * 8) frames = (size_t)LSX_DSD_LUT_BLOCK * 8;
    accepted = lut_pass(ctx, src, at + done, frames, pcm, produced);
    done += accepted;
    if (accepted < frames) { *invalid = 1; break; }
  }
  return done;
}

/* End of the start hold (real_frames <= LSX_DSD_EDGE_BITS decisions, in
 * ctx->edge with the newest in bit 0). Per channel, the start continuation
 * is the recognized idle cycle with its exact phase, else numeric zero; the
 * held decisions are kept for their ingestion after it. */
static void lut_start(lsx_dsd_reconstruction *ctx)
{
  lsx_dsd_lut *lut = ctx->lut;
  const uint64_t n = ctx->real_frames;
  unsigned c;
  uint64_t i;
  for (c = 0; c < ctx->info.channels; ++c) {
    uint64_t w = 0;
    lut->cycle[c] = (uint8_t)(n >= LSX_DSD_EDGE_BITS ? idle_cycle(ctx->edge[c]) : 0);
    for (i = 0; i < n; ++i) w |= ((ctx->edge[c] >> (n - 1 - i)) & 1u) << i;
    lut->held_bits[c] = w;
  }
  lut->held = n;
  lut->holding = 0;
}

/* After the hold: ingest the start continuation, then the held decisions,
 * within the output limit. Returns nonzero once both are complete. */
static int lut_replay(lsx_dsd_reconstruction *ctx, size_t limit, double *pcm,
    size_t *produced)
{
  lsx_dsd_lut *lut = ctx->lut;
  int invalid = 0;
  if (lut->pos < lut->off && *produced < limit)
    (void)lut_ingest(ctx, NULL, 0, (size_t)(lut->off - lut->pos),
                     limit - *produced, pcm, produced, &invalid);
  if (lut->pos >= lut->off && lut->pos < lut->off + lut->held &&
      *produced < limit) {
    lut_source src;
    memset(&src, 0, sizeof(src));
    src.words = lut->held_bits;
    src.stride = 1;
    (void)lut_ingest(ctx, &src, (size_t)(lut->pos - lut->off),
                     (size_t)(lut->off + lut->held - lut->pos),
                     limit - *produced, pcm, produced, &invalid);
  }
  return lut->pos >= lut->off + lut->held;
}

/* Streaming with the start hold: the first LSX_DSD_EDGE_BITS decisions are
 * validated and recorded in ctx->edge only; once they are known, the start
 * continuation and the held decisions are ingested, then the new input. */
static sox_dsd_status_t lut_process(lsx_dsd_reconstruction *ctx,
    const sox_sample_t *bits, const sox_dsd_packed_block_t *packed,
    size_t start, size_t avail, size_t limit, double *pcm,
    size_t *input_frames, size_t *output_frames)
{
  lsx_dsd_lut *lut = ctx->lut;
  const unsigned channels = ctx->info.channels;
  size_t consumed = 0, produced = 0;
  int invalid = 0, replayed = 0;
  unsigned c;
  while (lut->holding && consumed < avail &&
         ctx->real_frames < LSX_DSD_EDGE_BITS) {
    if (!packed)
      for (c = 0; c < channels; ++c) {
        const sox_sample_t x = bits[consumed * channels + c];
        if (x != SOX_SAMPLE_MAX && x != -SOX_SAMPLE_MAX) invalid = 1;
      }
    if (invalid) break;
    for (c = 0; c < channels; ++c)
      ctx->edge[c] = (ctx->edge[c] << 1) | (packed ?
          lsx_dsd_packed_bit(packed, start + consumed, c) :
          (unsigned)(bits[consumed * channels + c] == SOX_SAMPLE_MAX));
    ++consumed; ++ctx->real_frames;
  }
  if (!invalid && lut->holding && ctx->real_frames == LSX_DSD_EDGE_BITS)
    lut_start(ctx);
  if (!invalid && !lut->holding)
    replayed = lut_replay(ctx, limit, pcm, &produced);
  if (!invalid && replayed && consumed < avail) {
    lut_source src;
    size_t take;
    memset(&src, 0, sizeof(src));
    src.bits = bits;
    src.packed = packed;
    src.start = start;
    take = lut_ingest(ctx, &src, consumed, avail - consumed, limit - produced,
                      pcm, &produced, &invalid);
    consumed += take;
    ctx->real_frames += take;
  }
  *input_frames = consumed;
  *output_frames = produced;
  if (invalid) return ctx->error = SOX_DSD_BAD_ARGUMENT;
  return consumed < avail || (!lut->holding && !replayed) ?
      SOX_DSD_NEED_OUTPUT : SOX_DSD_NEED_INPUT;
}

/* Finite tail: each composite output beyond the last frame advances every
 * remaining stage by one input and so yields at most one output frame. The
 * start continuation and the held decisions of a stream shorter than the
 * hold are ingested first (lut_start has run when finish began). */
static void lut_finish(lsx_dsd_reconstruction *ctx, double *pcm,
    size_t capacity, size_t *produced)
{
  lsx_dsd_lut *lut = ctx->lut;
  const unsigned channels = ctx->info.channels;
  if (!lut_replay(ctx, capacity, pcm, produced)) return;
  while (*produced < capacity && ctx->emitted < ctx->wanted) {
    size_t made = 0;
    unsigned c;
    for (c = 0; c < channels; ++c) {
      const double y = lut_direct(ctx, c, lut->next, lut->pos);
      const double *out;
      made = lut_tails(lut, c, &y, 1, &out);
      if (made) ctx->frame[c] = out[0];
    }
    lut->next += 8;
    if (made && ctx->raw_outputs++ >= lut->skip) {
      for (c = 0; c < channels; ++c)
        pcm[*produced * channels + c] = ctx->frame[c];
      ++ctx->emitted;
      ++*produced;
    }
  }
}

sox_dsd_status_t lsx_dsd_reconstruction_create_kernel(
    uint32_t rate, lsx_dsd_decode profile, unsigned channels,
    const char *kernel_fir, lsx_dsd_reconstruction **out)
{
  lsx_dsd_reconstruction *ctx;
  const bank *last;
  const lsx_dsd_frontend_profile *desc;
  size_t elements = 0, offset = 0, c, ctx_bytes, stage_bytes, frame_bytes, history_bytes;
  uint64_t G = 0;
  unsigned depth, j;
  if (!out) return SOX_DSD_BAD_ARGUMENT;
  *out = NULL;
  desc = lsx_dsd_frontend_profile_find(rate,profile);
  if (!channels) return SOX_DSD_BAD_ARGUMENT;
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
  ctx = calloc(1, ctx_bytes);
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
  if (lsx_dsd_kernel_select_fir_rate(kernel_fir,rate,&ctx->fir)) goto unsupported_kernel;
  ctx->info.delay_native_frames = G;
  ctx->info.discard_frames = G / ctx->info.factor;
  for (j = 0; j < depth; ++j)
    ctx->info.phases[j] = (unsigned)((G >> j) & 1u);
  if (ctx->fir == &lsx_dsd_kernel_lut) {
    /* The generated tables serve one output phase; every profile's first
     * three stages give it. The per-frame rings are never used. */
    if (depth <= LSX_DSD_LUT_FOLDED_STAGES || (G & 7u) != LSX_DSD_LUT_PHASE)
      goto unsupported_kernel;
    /* Its virtual stream starts with the cascade's warm-up support (see
     * prime_idle_edge): G/D + warm/D raw outputs precede native time zero. */
    const uint64_t D = ctx->info.factor, support = 2 * G;
    const uint64_t warm = (support / D + (support % D != 0)) * D;
    ctx->frame = calloc(channels, sizeof(*ctx->frame));
    if (!ctx->frame) goto no_memory;
    ctx->lut = lut_create(G, depth, last->coeff, last->taps, channels, warm,
                          G / D + warm / D);
    if (!ctx->lut) goto no_memory;
    ctx->info.allocated_bytes = ctx_bytes + frame_bytes + ctx->lut->allocated;
    *out = ctx;
    return SOX_DSD_OK;
  }
  ctx->stages = calloc((size_t)channels * depth, sizeof(*ctx->stages));
  ctx->frame = calloc(channels, sizeof(*ctx->frame));
  ctx->histories = allocate_aligned(elements * sizeof(double), &ctx->histories_raw);
  if (!ctx->stages || !ctx->frame || !ctx->histories) goto no_memory;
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
  ctx->info.allocated_bytes = ctx_bytes + stage_bytes + frame_bytes + history_bytes;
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

const char *lsx_dsd_reconstruction_kernel_name(const lsx_dsd_reconstruction *ctx)
{
  return ctx && ctx->fir ? ctx->fir->name : NULL;
}

typedef int (*edge_feed)(lsx_dsd_reconstruction *, unsigned, unsigned,
                         double, double *);

/* The initial 64 actual decisions have already entered the causal cascade,
 * but G >= 64 guarantees none of its centered outputs can have escaped.
 * Rebuild only a recognized channel: fill its complete causal support with
 * phase-continuous history, reset the stage counters (not the filled rings)
 * and replay the actual first 64 decisions. The synthetic feed count is a
 * multiple of D and eight. Thus all stage phases, raw output counts, delay
 * compensation and real input/output accounting retain their original clocks.
 * No output from priming/replay is published; ordinary interior feed remains
 * directly bound to its selected kernel. */
static void prime_idle_edge(lsx_dsd_reconstruction *ctx, unsigned c,
                            edge_feed feed)
{
  const unsigned cycle = idle_cycle(ctx->edge[c]);
  const uint64_t D = ctx->info.factor;
  const uint64_t support = 2 * ctx->info.delay_native_frames;
  const uint64_t warm = (support / D + (support % D != 0)) * D;
  stage_state *st = ctx->stages + (size_t)c * ctx->info.stages;
  unsigned j;
  uint64_t i;
  if (!cycle) return;
  for (j = 0; j < ctx->info.stages; ++j) {
    memset(st[j].ring, 0, 2 * st[j].taps * sizeof(double));
    st[j].head = 0;
    st[j].samples = 0;
  }
  for (i = 0; i < warm; ++i)
    (void)feed(ctx, c, 0, (cycle >> (7u - (i & 7u))) & 1u ? 1.0 : -1.0,
               &ctx->frame[c]);
  for (j = 0; j < ctx->info.stages; ++j)
    st[j].samples = 0;
  for (i = 0; i < LSX_DSD_EDGE_BITS; ++i)
    (void)feed(ctx, c, 0, (ctx->edge[c] >> (63u - i)) & 1u ? 1.0 : -1.0,
               &ctx->frame[c]);
}

/* Once finish starts, edge[c] contains only a recognized trailing cycle,
 * or zero for the original numeric-zero extension. Stage 0's sample count
 * is the chronological native clock, including prior padding; subtract the
 * accepted real count to continue even across an interrupted finish call. */
static double edge_padding(const lsx_dsd_reconstruction *ctx, unsigned c)
{
  uint64_t k;
  if (!ctx->edge[c]) return 0.0;
  k = ctx->stages[(size_t)c * ctx->info.stages].samples - ctx->real_frames;
  return edge_tail_value(ctx, c, k);
}

#define LSX_DSD_RECORD_PREFIX(FEED, BIT) do {                                \
  if (ctx->real_frames < LSX_DSD_EDGE_BITS) {                                \
    ctx->edge[c] = (ctx->edge[c] << 1) | (unsigned)(BIT);                     \
    if (ctx->real_frames == LSX_DSD_EDGE_BITS - 1)                           \
      prime_idle_edge(ctx, c, FEED);                                         \
  }                                                                         \
} while (0)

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
    if (!pad) LSX_DSD_RECORD_PREFIX(feed_scalar, x > 0.0);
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
    if (!pad) LSX_DSD_RECORD_PREFIX(feed_sse2, x > 0.0);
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
    if (!pad) LSX_DSD_RECORD_PREFIX(feed_avx1, x > 0.0);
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
    if (!pad) LSX_DSD_RECORD_PREFIX(feed_avx2, x > 0.0);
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
    if (!pad) LSX_DSD_RECORD_PREFIX(feed_avx512, x > 0.0);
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
sox_dsd_status_t lsx_dsd_reconstruction_process(
    lsx_dsd_reconstruction *ctx, const sox_sample_t *bits,
    size_t *input_frames, double *pcm, size_t *output_frames)
{
  size_t avail, limit, consumed = 0, produced = 0;
  sox_dsd_status_t status = SOX_DSD_NEED_INPUT;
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
  if (ctx->real_frames > UINT64_MAX - ctx->info.delay_native_frames - ctx->info.factor ||
      avail > UINT64_MAX - ctx->info.delay_native_frames - ctx->info.factor - ctx->real_frames ||
      (ctx->info.channels && avail > SIZE_MAX / ctx->info.channels) ||
      (ctx->info.channels && limit > SIZE_MAX / ctx->info.channels)) {
    ctx->error = SOX_DSD_NUMERIC_ERROR;
    return ctx->error;
  }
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
  if (ctx->lut) {
    status = lut_process(ctx, bits, NULL, 0, avail, limit, pcm,
                         &consumed, &produced);
    if (status == SOX_DSD_BAD_ARGUMENT) {
      *input_frames = consumed; *output_frames = produced;
      return status;
    }
  }
  else if (ctx->fir == &lsx_dsd_kernel_scalar)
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
    size_t i;
    unsigned c;
    for (i = suffix_start(ctx, consumed); i < consumed; ++i)
      for (c = 0; c < ctx->info.channels; ++c)
        ctx->edge[c] = (ctx->edge[c] << 1) |
            (bits[i * ctx->info.channels + c] == SOX_SAMPLE_MAX);
  }
  *input_frames = consumed;
  *output_frames = produced;
  if (consumed < avail || status == SOX_DSD_NEED_OUTPUT) return SOX_DSD_NEED_OUTPUT;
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
  sox_dsd_status_t status = SOX_DSD_NEED_INPUT;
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
      avail > b->frames - start ||
      (ctx->info.channels && limit > SIZE_MAX / ctx->info.channels))
    return ctx->error = SOX_DSD_BAD_ARGUMENT;
  if (ctx->real_frames > UINT64_MAX - ctx->info.delay_native_frames - ctx->info.factor ||
      avail > UINT64_MAX - ctx->info.delay_native_frames - ctx->info.factor - ctx->real_frames)
    return ctx->error = SOX_DSD_NUMERIC_ERROR;
#define LSX_DSD_STREAM_PACKED(FEED) do {                                    \
  while (consumed < avail && produced < limit) {                            \
    unsigned c;                                                             \
    int got = 0;                                                            \
    for (c = 0; c < ctx->info.channels; ++c) {                               \
      unsigned bit = lsx_dsd_packed_bit(b,start+consumed,c);                \
      double x = bit ? 1.0 : -1.0;                                          \
      int event = FEED(ctx,c,0,x,&ctx->frame[c]);                            \
      LSX_DSD_RECORD_PREFIX(FEED, bit);                                        \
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
  if (ctx->lut) {
    status = lut_process(ctx, NULL, b, start, avail, limit, pcm,
                         &consumed, &produced);
    if (status == SOX_DSD_BAD_ARGUMENT) {
      *input_frames = consumed; *output_frames = produced;
      return status;
    }
  }
  else if (ctx->fir == &lsx_dsd_kernel_scalar)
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
    size_t i;
    unsigned c;
    for (i = suffix_start(ctx, consumed); i < consumed; ++i)
      for (c = 0; c < ctx->info.channels; ++c)
        ctx->edge[c] = (ctx->edge[c] << 1) |
            lsx_dsd_packed_bit(b, start + i, c);
  }
  *input_frames = consumed;
  *output_frames = produced;
  return consumed < avail || status == SOX_DSD_NEED_OUTPUT ?
      SOX_DSD_NEED_OUTPUT : SOX_DSD_NEED_INPUT;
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
  if (!ctx->finish_started) {
    const uint64_t D = ctx->info.factor;
    uint64_t wanted = ctx->real_frames / D + (ctx->real_frames % D != 0);
    /* Index arithmetic for lookahead cannot wrap at the uint64 limit. */
    if (wanted && (wanted - 1 > (UINT64_MAX - ctx->info.delay_native_frames) / D ||
                   ctx->real_frames > UINT64_MAX - ctx->info.delay_native_frames - D)) {
      ctx->error = SOX_DSD_NUMERIC_ERROR;
      return SOX_DSD_NUMERIC_ERROR;
    }
    unsigned c;
    /* A stream shorter than the lut hold: its start continuation reads the
     * held decisions in edge[], before edge[] turns into the end cycle. */
    if (ctx->lut && ctx->lut->holding) lut_start(ctx);
    for (c = 0; c < ctx->info.channels; ++c)
      ctx->edge[c] = ctx->real_frames >= LSX_DSD_EDGE_BITS ?
          idle_cycle(ctx->edge[c]) : 0;
    ctx->wanted = wanted;
    ctx->finish_started = 1;
  }
#define LSX_DSD_FINISH_FRAMES(ACCEPT) do {                                   \
  while (produced < capacity && ctx->emitted < ctx->wanted)                 \
    produced += ACCEPT(ctx, NULL, 1, pcm, produced);                        \
} while (0)
  if (ctx->lut)
    lut_finish(ctx, pcm, capacity, &produced);
  else if (ctx->fir == &lsx_dsd_kernel_scalar)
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

#undef LSX_DSD_RECORD_PREFIX

sox_dsd_status_t lsx_dsd_reconstruction_info_get(
    const lsx_dsd_reconstruction *ctx, lsx_dsd_reconstruction_info *out)
{
  if (!ctx || !out) return SOX_DSD_BAD_ARGUMENT;
  *out = ctx->info;
  return SOX_DSD_OK;
}

void lsx_dsd_reconstruction_destroy(lsx_dsd_reconstruction *ctx)
{
  if (!ctx) return;
  lut_destroy(ctx->lut);
  free(ctx->histories_raw);
  free(ctx->stages);
  free(ctx->frame);
  free(ctx);
}
