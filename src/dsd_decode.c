/* P06: bounded scalar cascade of factor-two FIR decimators.
 *
 * Each ring has a mirrored halo: a write to p and p+L makes the L oldest-
 * to-newest samples contiguous at ring+p+1, including wrap.  No block memmove
 * or file-sized allocation is needed.  The native index selected by the stage
 * phases is G mod D; discard G / D causal outputs and the first returned
 * intermediate sample is centered at native time zero.  At EOF, append only
 * numeric +0.0 to the first stage until ceil(N/D) centered samples exist.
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

/* Composite output c of the folded stages 0..2 completes at native index
 * next = (G mod 8) + 8c, exactly where the cascade's stage 2 emits it. The
 * bit store is per channel, chronological and LSB-first: native index q is
 * bit q&7 of stream byte q>>3, held at bytes[q/8 - base]. */
typedef struct lsx_dsd_lut {
  unsigned tails;
  const lsx_dsd_kernel *block;   /* tail block FIR; lanes keep scalar order */
  uint64_t pos, next, base;      /* frames ingested, next composite, byte base */
  uint8_t *bytes;                /* channels x LSX_DSD_LUT_SPAN */
  lut_stage *stage;              /* channels x tails */
  double *work;                  /* 3 x LSX_DSD_LUT_WORK composite/tail outputs */
  double *scratch;               /* longest history + LSX_DSD_LUT_WORK */
  void *raw;
  size_t allocated;
} lsx_dsd_lut;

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

/* ------------------------------------------------------------------------
 * lut tier.
 *
 * Stages 0..2 of every profile are the same 57-tap half-band. Their exact
 * composite (dsd_coeffs_lut.h) is applied to packed bits: for a fixed output
 * phase r = G mod 8, table t maps the byte t positions before the output's
 * byte to the signed sum of its eight coefficients, so one composite output
 * costs one table read per nonzero table. Windows that reach before the
 * first native frame or past the last one are evaluated directly with
 * numeric zeros there, which is the finite operator of section 6.4. Stages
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

static lsx_dsd_lut *lut_create(uint64_t G, unsigned depth, const double *last,
    size_t last_taps, unsigned channels)
{
  lsx_dsd_lut *lut;
  size_t o_bytes, o_stage, o_hist, o_work, o_scratch, total, history = 0;
  unsigned j, c, tails;
  char *base;
  double *hist;
  if (depth <= LSX_DSD_LUT_FOLDED_STAGES || depth > LSX_DSD_MAX_STAGES ||
      !channels || (G & 7u) != LSX_DSD_LUT_PHASE) return NULL;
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
  total = o_scratch + (last_taps - 1 + LSX_DSD_LUT_WORK) * sizeof(double);
  lut = calloc(1, sizeof(*lut));
  if (!lut) return NULL;
  base = (char *)allocate_aligned(total, &lut->raw);
  if (!base) { free(lut); return NULL; }
  lut->allocated = sizeof(*lut) + total + LSX_DSD_ALIGN - 1;
  lut->bytes = (uint8_t *)(base + o_bytes);
  lut->stage = (lut_stage *)(void *)(base + o_stage);
  lut->work = (double *)(void *)(base + o_work);
  lut->scratch = (double *)(void *)(base + o_scratch);
  lut->tails = tails;
  lut->next = LSX_DSD_LUT_PHASE;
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

/* Direct composite with numeric zeros outside [0, end): file edges only. */
static double lut_direct(const lsx_dsd_lut *lut, unsigned c, uint64_t s,
    uint64_t end)
{
  const double *h = lsx_dsd_coeff_lut_composite;
  const uint8_t *b = lut->bytes + (size_t)c * LSX_DSD_LUT_SPAN;
  double y = 0.0;
  size_t k;
  for (k = 0; k < LSX_DSD_LUT_TAPS; ++k) {
    uint64_t q;
    if (h[k] == 0.0 || s < k) continue;
    q = s - k;
    if (q >= end) continue;
    y += ((b[(size_t)((q >> 3) - lut->base)] >> (q & 7)) & 1u) ? h[k] : -h[k];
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

/* Ingest up to `frames` frames and emit their completed outputs. Returns
 * the frames accepted: fewer only at a noncanonical expanded value. */
static size_t lut_pass(lsx_dsd_reconstruction *ctx, const sox_sample_t *bits,
    const sox_dsd_packed_block_t *packed, size_t start, size_t frames,
    double *pcm, size_t *produced)
{
  lsx_dsd_lut *lut = ctx->lut;
  const unsigned channels = ctx->info.channels;
  uint64_t s, end, skip = 0, raw = ctx->raw_outputs;
  size_t m = 0, made = 0, accepted = frames;
  unsigned c;
  lut_compact(lut, channels);
  for (c = 0; c < channels; ++c) {
    if (packed) lut_append_packed(lut, c, packed, start, frames);
    else {
      size_t ok = lut_append_expanded(lut, c, bits + c, channels, frames);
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
      comp[m++] = byte >= LSX_DSD_LUT_TABLE_LAST ?
          lut_tables(b + (size_t)(byte - lut->base)) :
          lut_direct(lut, c, s, end);
    }
    made = lut_tails(lut, c, comp, m, &out);
    skip = raw >= ctx->info.discard_frames ? 0 :
        ctx->info.discard_frames - raw;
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

/* Frame-exact streaming: consume exactly through the native frame that
 * completes the `limit`-th emitted output, as the per-frame cascade does. */
static sox_dsd_status_t lut_process(lsx_dsd_reconstruction *ctx,
    const sox_sample_t *bits, const sox_dsd_packed_block_t *packed,
    size_t start, size_t avail, size_t limit, double *pcm,
    size_t *input_frames, size_t *output_frames)
{
  lsx_dsd_lut *lut = ctx->lut;
  const uint64_t D = ctx->info.factor, G = ctx->info.delay_native_frames;
  const uint64_t first = ctx->raw_outputs > ctx->info.discard_frames ?
      ctx->raw_outputs : ctx->info.discard_frames;
  size_t take = avail, done = 0, produced = 0;
  int invalid = 0;
  /* Raw output R completes at native index (G mod D) + D*R. */
  if (first <= UINT64_MAX - (limit - 1)) {
    const uint64_t R = first + (limit - 1);
    if (R <= (UINT64_MAX - G % D) / D) {
      const uint64_t at = G % D + D * R;
      if (at >= lut->pos && at - lut->pos < take) take = (size_t)(at - lut->pos) + 1;
    }
  }
  while (done < take) {
    size_t frames = take - done, accepted;
    if (frames > (size_t)LSX_DSD_LUT_BLOCK * 8) frames = (size_t)LSX_DSD_LUT_BLOCK * 8;
    accepted = lut_pass(ctx, packed ? NULL : bits + done * ctx->info.channels,
                        packed, start + done, frames, pcm, &produced);
    done += accepted;
    if (accepted < frames) { take = done; invalid = 1; }
  }
  ctx->real_frames += take;
  *input_frames = take;
  *output_frames = produced;
  if (invalid) return ctx->error = SOX_DSD_BAD_ARGUMENT;
  return take < avail ? SOX_DSD_NEED_OUTPUT : SOX_DSD_NEED_INPUT;
}

/* Finite tail: each composite output beyond the last frame advances every
 * remaining stage by one input and so yields at most one output frame. */
static void lut_finish(lsx_dsd_reconstruction *ctx, double *pcm,
    size_t capacity, size_t *produced)
{
  lsx_dsd_lut *lut = ctx->lut;
  const unsigned channels = ctx->info.channels;
  while (*produced < capacity && ctx->emitted < ctx->wanted) {
    size_t made = 0;
    unsigned c;
    for (c = 0; c < channels; ++c) {
      const double y = lut_direct(lut, c, lut->next, lut->pos);
      const double *out;
      made = lut_tails(lut, c, &y, 1, &out);
      if (made) ctx->frame[c] = out[0];
    }
    lut->next += 8;
    if (made && ctx->raw_outputs++ >= ctx->info.discard_frames) {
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
  size_t elements = 0, offset = 0, c;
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
  ctx = calloc(1, sizeof(*ctx));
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
  if (G != desc->delay_native_frames) goto invalid_size;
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
    ctx->frame = calloc(channels, sizeof(*ctx->frame));
    if (!ctx->frame) goto no_memory;
    ctx->lut = lut_create(G, depth, last->coeff, last->taps, channels);
    if (!ctx->lut) goto no_memory;
    ctx->info.allocated_bytes = sizeof(*ctx) + channels * sizeof(double)
        + ctx->lut->allocated;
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
  ctx->info.allocated_bytes = sizeof(*ctx) + channels * depth * sizeof(stage_state)
      + channels * sizeof(double) + elements * sizeof(double) + LSX_DSD_ALIGN - 1;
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
    double x = pad ? 0.0 : (bits[c] == SOX_SAMPLE_MAX ? 1.0 : -1.0);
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
    double x = pad ? 0.0 : (bits[c] == SOX_SAMPLE_MAX ? 1.0 : -1.0);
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
    double x = pad ? 0.0 : (bits[c] == SOX_SAMPLE_MAX ? 1.0 : -1.0);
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
    double x = pad ? 0.0 : (bits[c] == SOX_SAMPLE_MAX ? 1.0 : -1.0);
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
    double x = pad ? 0.0 : (bits[c] == SOX_SAMPLE_MAX ? 1.0 : -1.0);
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
  if (ctx->lut)
    return lut_process(ctx, bits, NULL, 0, avail, limit, pcm,
                       input_frames, output_frames);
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
  *input_frames = consumed;
  *output_frames = produced;
  if (consumed < avail) return SOX_DSD_NEED_OUTPUT;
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
      double x = lsx_dsd_packed_bit(b,start+consumed,c) ? 1.0 : -1.0;       \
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
  if (ctx->lut)
    return lut_process(ctx, NULL, b, start, avail, limit, pcm,
                       input_frames, output_frames);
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
  *input_frames = consumed;
  *output_frames = produced;
  return consumed < avail ? SOX_DSD_NEED_OUTPUT : SOX_DSD_NEED_INPUT;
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
