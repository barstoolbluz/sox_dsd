/* lut FIR tier equivalence against the scalar reconstruction oracle.
 *
 * The production decoder sources are included, as in the existing
 * decode-optimization and allocation probes, to reach the tail kernel and
 * to inject allocation failures. No production test hook is added.
 *
 *  1. Lock-step streaming: scalar and lut receive identical call schedules;
 *     every call must report the same consumed count, produced count and
 *     status, and every sample must agree within the section 8.6 envelope.
 *  2. Chunking invariance: any schedule reproduces the one-call lut output
 *     bit for bit.
 *  3. Packed parity: every bit offset, both bit orders, planar and
 *     interleaved byte layouts reproduce the expanded lut output bit for bit.
 *  4. Noncanonical input: the error prefix matches the oracle exactly.
 *  5. Tail-kernel invariance: every available block tier is bit-identical.
 *  6. Public decoder: all admitted PCM clocks at every native clock.
 *  7. Selection policy and allocation-failure cleanup. */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <float.h>

static unsigned fault_calls, fault_at;
static void *fault_calloc(size_t n, size_t sz)
{
  if (fault_at && ++fault_calls == fault_at) return NULL;
  return calloc(n, sz);
}
#define calloc fault_calloc
#include "../../../src/dsd_decode.c"
#include "../../../src/dsd_public.c"
#undef calloc

static unsigned long checks, cases;
static double worst;
#define REQUIRE(x) do { ++checks; if (!(x)) { \
  fprintf(stderr, "lut test line %d: %s\n", __LINE__, #x); exit(1); } } while (0)

static const uint32_t natives[] = {2822400, 5644800, 11289600, 22579200, 45158400};
static const uint32_t pcms[] = {44100, 48000, 88200, 96000, 176400, 192000,
                                352800, 384000, 705600, 1411200};

static uint32_t rng = 0x2545f491u;
static uint32_t next_random(void)
{
  rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
  return rng;
}

/* Native bits per channel, 0/1, with a mix of random and run-length content
 * so that both busy and quiet byte patterns are exercised. */
static uint8_t *make_bits(size_t n, unsigned channels)
{
  uint8_t *b = malloc(n * channels + 1);
  size_t i;
  REQUIRE(b);
  for (i = 0; i < n * channels; ++i) {
    size_t f = i / channels;
    b[i] = (f / 700) % 3 == 1 ? (uint8_t)((f / 37) & 1) : (uint8_t)(next_random() & 1);
  }
  return b;
}

static sox_sample_t *expand(const uint8_t *b, size_t n, unsigned channels)
{
  sox_sample_t *x = malloc((n * channels + 1) * sizeof(*x));
  size_t i;
  REQUIRE(x);
  for (i = 0; i < n * channels; ++i) x[i] = b[i] ? SOX_SAMPLE_MAX : -SOX_SAMPLE_MAX;
  return x;
}

/* Section 8.6 acceptance envelope for one cascade sample. */
static double envelope(uint32_t rate, lsx_dsd_decode profile)
{
  const lsx_dsd_frontend_profile *p = lsx_dsd_frontend_profile_find(rate, profile);
  double prod = 1.0, sum = 0.0, l1;
  unsigned j, k, taps;
  const double *h;
  for (j = 0; j < p->stages; ++j) {
    const bank *bk = j + 1 == p->stages ?
        (p->last_bank == LSX_DSD_BANK_MASTER64_256 ? &m64 :
         p->last_bank == LSX_DSD_BANK_MASTER128 ? &m128 :
         p->last_bank == LSX_DSD_BANK_MASTER112_256_1024 ? &m112_256_1024 :
         p->last_bank == LSX_DSD_BANK_MASTER112_512 ? &m112_512 : &wide) : &hb;
    h = bk->coeff; taps = (unsigned)bk->taps;
    for (l1 = 0, k = 0; k < taps; ++k) l1 += fabs(h[k]);
    prod *= l1; sum += taps;
  }
  return 16 * DBL_EPSILON * sum * prod;
}

typedef struct { double *pcm; size_t frames; } result;

/* Stream one reconstruction context. sched=0: one call. Otherwise call
 * sizes and output capacities follow the seed. If `twin` is given, it runs
 * in lock step and every call must agree on counts and status. */
static result stream_recon(uint32_t rate, lsx_dsd_decode profile, unsigned ch,
    const char *tier, const sox_sample_t *x, size_t n, uint32_t sched,
    const char *twin, double tol)
{
  static const size_t ins[] = {1, 3, 8, 31, 257, 4096, 9, 70001, 2, 16384};
  static const size_t outs[] = {1, 2, 7, 64, 1, 300, 5000, 3};
  lsx_dsd_reconstruction *a = NULL, *b = NULL;
  result r = {NULL, 0};
  size_t cap, used = 0, made = 0, calls = 0;
  uint32_t s = sched;
  double *pb;
  REQUIRE(lsx_dsd_reconstruction_create_kernel(rate, profile, ch, tier, &a) == SOX_DSD_OK);
  if (twin)
    REQUIRE(lsx_dsd_reconstruction_create_kernel(rate, profile, ch, twin, &b) == SOX_DSD_OK);
  cap = n / a->info.factor + 2;
  r.pcm = calloc(cap * ch + 1, sizeof(double));
  pb = calloc(cap * ch + 1, sizeof(double));
  REQUIRE(r.pcm && pb);
  while (used < n) {
    size_t in = n - used, out = cap - made, in2, out2;
    sox_dsd_status_t st, st2;
    if (sched) {
      s = s * 1103515245u + 12345u;
      if (in > ins[(s >> 8) % 10]) in = ins[(s >> 8) % 10];
      if (out > outs[(s >> 16) % 8]) out = outs[(s >> 16) % 8];
    }
    in2 = in; out2 = out;
    st = lsx_dsd_reconstruction_process(a, x + used * ch, &in, r.pcm + made * ch, &out);
    if (b) {
      st2 = lsx_dsd_reconstruction_process(b, x + used * ch, &in2, pb + made * ch, &out2);
      REQUIRE(st == st2 && in == in2 && out == out2);
    }
    REQUIRE(st == SOX_DSD_NEED_INPUT || st == SOX_DSD_NEED_OUTPUT);
    REQUIRE(in || out);
    used += in; made += out;
    REQUIRE(++calls < 4 * n + 1000);
  }
  for (;;) {
    size_t out = cap - made, out2;
    sox_dsd_status_t st, st2;
    if (sched) { s = s * 1103515245u + 12345u; if (out > outs[(s >> 16) % 8]) out = outs[(s >> 16) % 8]; }
    out2 = out;
    st = lsx_dsd_reconstruction_finish(a, r.pcm + made * ch, &out);
    if (b) {
      st2 = lsx_dsd_reconstruction_finish(b, pb + made * ch, &out2);
      REQUIRE(st == st2 && out == out2);
    }
    made += out;
    if (st == SOX_DSD_DONE) break;
    REQUIRE(st == SOX_DSD_NEED_OUTPUT && out);
  }
  REQUIRE(made == n / a->info.factor + (n % a->info.factor != 0));
  if (b) {
    size_t i;
    for (i = 0; i < made * ch; ++i) {
      double d = fabs(r.pcm[i] - pb[i]);
      if (d > worst) worst = d;
      REQUIRE(d <= tol);
    }
  }
  r.frames = made;
  lsx_dsd_reconstruction_destroy(a);
  lsx_dsd_reconstruction_destroy(b);
  free(pb);
  ++cases;
  return r;
}

/* Build a packed descriptor for the same bits. layout 0: planar (DSF-like),
 * layout 1: byte-interleaved (DSDIFF-like). */
static uint8_t *pack(const uint8_t *bits, size_t n, unsigned ch, unsigned offset,
    int msb, int layout, sox_dsd_packed_block_t *d)
{
  size_t per = (offset + n + 7) / 8 + 1, total = per * ch, f;
  uint8_t *buf = calloc(total + 1, 1);
  unsigned c;
  REQUIRE(buf);
  for (c = 0; c < ch; ++c) for (f = 0; f < n; ++f) {
    size_t q = offset + f, byte = q / 8;
    unsigned bit = msb ? 7 - (unsigned)(q & 7) : (unsigned)(q & 7);
    size_t at = layout ? byte * ch + c : c * per + byte;
    if (bits[f * ch + c]) buf[at] |= (uint8_t)(1u << bit);
  }
  sox_dsd_packed_block_init(d);
  d->data = buf; d->bytes = total; d->frames = n; d->channels = ch;
  d->bit_offset = offset; d->last_valid_bits = (unsigned)((offset + n - 1) % 8 + 1);
  d->channel_stride = layout ? 1 : per; d->byte_stride = layout ? ch : 1;
  d->bit_order = msb ? SOX_DSD_PACKED_MSB : SOX_DSD_PACKED_LSB;
  return buf;
}

static result stream_packed(uint32_t rate, lsx_dsd_decode profile, unsigned ch,
    const sox_dsd_packed_block_t *d, uint32_t sched)
{
  static const size_t ins[] = {1, 5, 8, 63, 1000, 12345, 7, 3};
  lsx_dsd_reconstruction *a = NULL;
  result r = {NULL, 0};
  size_t cap, used = 0, made = 0;
  uint32_t s = sched;
  REQUIRE(lsx_dsd_reconstruction_create_kernel(rate, profile, ch, "lut", &a) == SOX_DSD_OK);
  cap = d->frames / a->info.factor + 2;
  r.pcm = calloc(cap * ch + 1, sizeof(double));
  REQUIRE(r.pcm);
  while (used < d->frames) {
    size_t in = d->frames - used, out = cap - made;
    sox_dsd_status_t st;
    s = s * 1103515245u + 12345u;
    if (in > ins[(s >> 8) % 8]) in = ins[(s >> 8) % 8];
    if ((s >> 20) % 3 == 0 && out > 2) out = 2;
    st = lsx_dsd_reconstruction_process_packed(a, d, used, &in, r.pcm + made * ch, &out);
    REQUIRE(st == SOX_DSD_NEED_INPUT || st == SOX_DSD_NEED_OUTPUT);
    used += in; made += out;
  }
  for (;;) {
    size_t out = cap - made;
    sox_dsd_status_t st = lsx_dsd_reconstruction_finish(a, r.pcm + made * ch, &out);
    made += out;
    if (st == SOX_DSD_DONE) break;
    REQUIRE(st == SOX_DSD_NEED_OUTPUT);
  }
  r.frames = made;
  lsx_dsd_reconstruction_destroy(a);
  ++cases;
  return r;
}

static void lockstep_and_invariance(void)
{
  static const size_t lengths[] = {0, 1, 2, 7, 8, 9, 56, 57, 64, 391, 392, 393, 400,
                                   1347, 1348, 1349, 2468, 4099, 50021};
  static const unsigned chans[] = {1, 2, 5};
  unsigned r, p, k, c;
  for (r = 0; r < 5; ++r) for (p = 0; p < 2; ++p) {
    const double tol = envelope(natives[r], (lsx_dsd_decode)p);
    for (k = 0; k < sizeof(lengths) / sizeof(*lengths); ++k)
      for (c = 0; c < 3; ++c) {
        const unsigned ch = chans[c];
        size_t n = lengths[k];
        uint8_t *bits;
        sox_sample_t *x;
        result one, many, step;
        if (r >= 3 && n > 4099) n = 4099 + 64 * 1024;   /* still past the long delays */
        bits = make_bits(n, ch);
        x = expand(bits, n, ch);
        one = stream_recon(natives[r], (lsx_dsd_decode)p, ch, "lut", x, n, 0, "scalar", tol);
        step = stream_recon(natives[r], (lsx_dsd_decode)p, ch, "lut", x, n, 0x9e37u + k, "scalar", tol);
        many = stream_recon(natives[r], (lsx_dsd_decode)p, ch, "lut", x, n, 0x51edu * (k + 1), NULL, 0);
        REQUIRE(one.frames == many.frames && one.frames == step.frames);
        REQUIRE(!memcmp(one.pcm, many.pcm, one.frames * ch * sizeof(double)));
        REQUIRE(!memcmp(one.pcm, step.pcm, one.frames * ch * sizeof(double)));
        if (n && k % 3 == 0) {
          unsigned offset, msb, layout;
          for (offset = 0; offset < 8; ++offset) for (msb = 0; msb < 2; ++msb)
            for (layout = 0; layout < 2; ++layout) {
              sox_dsd_packed_block_t d;
              uint8_t *buf = pack(bits, n, ch, offset, (int)msb, (int)layout, &d);
              result pk = stream_packed(natives[r], (lsx_dsd_decode)p, ch, &d,
                                        0x1234u + offset * 4 + msb * 2 + layout);
              REQUIRE(pk.frames == one.frames);
              REQUIRE(!memcmp(pk.pcm, one.pcm, one.frames * ch * sizeof(double)));
              free(pk.pcm); free(buf);
            }
        }
        free(one.pcm); free(many.pcm); free(step.pcm); free(x); free(bits);
      }
  }
}

/* Noncanonical value at frame k: same error, same prefix, same outputs. */
static void invalid_prefix(void)
{
  static const size_t at[] = {0, 1, 7, 8, 9, 31, 32, 33, 392, 393, 1347, 1348, 1349, 4000, 16391};
  unsigned r, c, k, cap;
  for (r = 0; r < 2; ++r) for (c = 1; c <= 3; ++c)
    for (k = 0; k < sizeof(at) / sizeof(*at); ++k) for (cap = 0; cap < 2; ++cap) {
      const size_t n = 20000;
      uint8_t *bits = make_bits(n, c);
      sox_sample_t *x = expand(bits, n, c);
      lsx_dsd_reconstruction *a = NULL, *b = NULL;
      double *pa = calloc(n * c, sizeof(double)), *pb = calloc(n * c, sizeof(double));
      size_t ia = n, ib = n, oa = cap ? 3 : n, ob = oa, i;
      sox_dsd_status_t sa, sb;
      x[at[k] * c + (c - 1)] = (k & 1) ? 0 : 12345;
      REQUIRE(lsx_dsd_reconstruction_create_kernel(natives[r], LSX_DSD_PROFILE_MASTERING, c, "lut", &a) == SOX_DSD_OK);
      REQUIRE(lsx_dsd_reconstruction_create_kernel(natives[r], LSX_DSD_PROFILE_MASTERING, c, "scalar", &b) == SOX_DSD_OK);
      sa = lsx_dsd_reconstruction_process(a, x, &ia, pa, &oa);
      sb = lsx_dsd_reconstruction_process(b, x, &ib, pb, &ob);
      REQUIRE(sa == sb && ia == ib && oa == ob);
      REQUIRE(a->real_frames == b->real_frames && a->error == b->error);
      for (i = 0; i < oa * c; ++i) REQUIRE(fabs(pa[i] - pb[i]) <= envelope(natives[r], LSX_DSD_PROFILE_MASTERING));
      if (sa == SOX_DSD_BAD_ARGUMENT) {
        size_t zero = 0, one = 1;
        REQUIRE(ia == at[k]);
        REQUIRE(lsx_dsd_reconstruction_finish(a, pa, &one) == SOX_DSD_BAD_ARGUMENT && !one);
        REQUIRE(lsx_dsd_reconstruction_process(a, x, &zero, pa, &one) == SOX_DSD_BAD_ARGUMENT);
      }
      lsx_dsd_reconstruction_destroy(a); lsx_dsd_reconstruction_destroy(b);
      free(pa); free(pb); free(x); free(bits);
      ++cases;
    }
}

/* Every block tier the host can run yields identical tail arithmetic. */
static void tail_kernels(void)
{
  static const char *tiers[] = {"scalar", "sse2", "avx1", "avx2", "avx512"};
  unsigned r, t, ran = 0;
  for (r = 0; r < 5; ++r) {
    const size_t n = 70001; const unsigned ch = 2;
    uint8_t *bits = make_bits(n, ch);
    sox_sample_t *x = expand(bits, n, ch);
    double *ref = NULL; size_t ref_n = 0;
    for (t = 0; t < 5; ++t) {
      const lsx_dsd_kernel *k = NULL;
      lsx_dsd_reconstruction *a = NULL;
      double *pcm; size_t in = n, out = n, made, more;
      if (lsx_dsd_kernel_select(LSX_DSD_FIR, tiers[t], &k)) continue;
      REQUIRE(lsx_dsd_reconstruction_create_kernel(natives[r], LSX_DSD_PROFILE_MASTERING, ch, "lut", &a) == SOX_DSD_OK);
      a->lut->block = k;
      pcm = calloc(n * ch, sizeof(double));
      REQUIRE(lsx_dsd_reconstruction_process(a, x, &in, pcm, &out) == SOX_DSD_NEED_INPUT);
      made = out; more = n - made;
      REQUIRE(lsx_dsd_reconstruction_finish(a, pcm + made * ch, &more) == SOX_DSD_DONE);
      made += more;
      if (!ref) { ref = pcm; ref_n = made; }
      else { REQUIRE(made == ref_n && !memcmp(ref, pcm, made * ch * sizeof(double))); free(pcm); }
      lsx_dsd_reconstruction_destroy(a);
      ++ran;
    }
    free(ref); free(x); free(bits);
  }
  fprintf(stderr, "  tail kernels: %u tier runs bit-identical\n", ran);
}

/* Public decoder at every admitted PCM clock, lut against scalar. */
static void public_decoder(void)
{
  unsigned r, o, p;
  for (r = 0; r < 5; ++r) for (o = 0; o < 10; ++o) for (p = 0; p < 2; ++p) {
    const size_t n = 60013; const unsigned ch = 2;
    uint8_t *bits = make_bits(n, ch);
    sox_sample_t *x = expand(bits, n, ch);
    double *out[2]; size_t made[2];
    unsigned t;
    for (t = 0; t < 2; ++t) {
      sox_dsd_decode_options_t opt;
      sox_dsd_decoder_t *d = NULL;
      size_t used = 0, want, calls = 0;
      uint32_t s = 77 + o;
      sox_dsd_decode_options_init_extended(&opt);
      opt.native_hz = natives[r]; opt.output_hz = pcms[o]; opt.channels = ch;
      opt.profile = (sox_dsd_decode_profile_t)p; opt.kernel_fir = t ? "lut" : "scalar";
      REQUIRE(sox_dsd_decoder_create(&opt, &d) == SOX_DSD_OK);
      want = (size_t)(((uint64_t)n * pcms[o] + natives[r] / 2) / natives[r]);
      out[t] = calloc((want + 8) * ch, sizeof(double)); made[t] = 0;
      while (used < n) {
        size_t in = n - used, cap = want + 8 - made[t];
        sox_dsd_status_t st;
        s = s * 1103515245u + 12345u;
        if (t && in > 5000 + (s >> 20) % 3000) in = 5000 + (s >> 20) % 3000;
        if (t && (s >> 12) % 4 == 0 && cap > 3) cap = 3;
        st = sox_dsd_decoder_process(d, x + used * ch, &in, out[t] + made[t] * ch, &cap);
        REQUIRE(st == SOX_DSD_NEED_INPUT || st == SOX_DSD_NEED_OUTPUT);
        used += in; made[t] += cap;
        REQUIRE(made[t] <= ((uint64_t)used * pcms[o] + natives[r] / 2) / natives[r]);
        REQUIRE(++calls < 10 * n);
      }
      for (;;) {
        size_t cap = want + 8 - made[t];
        sox_dsd_status_t st = sox_dsd_decoder_finish(d, out[t] + made[t] * ch, &cap);
        made[t] += cap;
        if (st == SOX_DSD_DONE) break;
        REQUIRE(st == SOX_DSD_NEED_OUTPUT && cap);
      }
      REQUIRE(made[t] == want);
      REQUIRE(!strcmp(lsx_dsd_decoder_kernel_name(d), t ? "lut" : "scalar"));
      sox_dsd_decoder_destroy(d);
    }
    REQUIRE(made[0] == made[1]);
    {
      size_t i;
      /* The final SRC does not enlarge an input deviation by more than its
       * own gain; 1e-12 leaves four decades of margin above the observed. */
      for (i = 0; i < made[0] * ch; ++i) {
        double dd = fabs(out[0][i] - out[1][i]);
        if (dd > worst) worst = dd;
        REQUIRE(dd <= 1e-12);
      }
    }
    free(out[0]); free(out[1]); free(x); free(bits);
    ++cases;
  }
}

static void policy(void)
{
  const lsx_dsd_kernel *k = NULL;
  const unsigned all = LSX_DSD_CPU_SSE2 | LSX_DSD_CPU_AVX1 | LSX_DSD_CPU_AVX2 | LSX_DSD_CPU_AVX512F;
  unsigned r;
  for (r = 0; r < 5; ++r) {
    REQUIRE(!lsx_dsd_kernel_select_fir_rate_features(NULL, all, natives[r], &k));
#if !defined(__i386__) && FLT_EVAL_METHOD == 0
    REQUIRE(!strcmp(k->name, "lut"));
#endif
    REQUIRE(!lsx_dsd_kernel_select_fir_rate_features("auto", 0, natives[r], &k));
#if !defined(__i386__) && FLT_EVAL_METHOD == 0
    REQUIRE(!strcmp(k->name, "lut"));
#endif
    REQUIRE(!lsx_dsd_kernel_select_fir_rate_features("lut", 0, natives[r], &k) && k == &lsx_dsd_kernel_lut);
    REQUIRE(!lsx_dsd_kernel_select_fir_rate_features("scalar", all, natives[r], &k) && k == &lsx_dsd_kernel_scalar);
  }
  /* A clock outside the covered list, or none, does not select lut. */
  REQUIRE(!lsx_dsd_kernel_select_fir_rate_features(NULL, all, 3072000, &k) && strcmp(k->name, "lut"));
  REQUIRE(!lsx_dsd_kernel_select_fir_rate_features(NULL, all, 0, &k) && strcmp(k->name, "lut"));
  /* Rate-less entry points keep the established automatic choice. */
  REQUIRE(!lsx_dsd_kernel_select_features(LSX_DSD_FIR, NULL, all, &k) && strcmp(k->name, "lut"));
  REQUIRE(!lsx_dsd_kernel_select_features(LSX_DSD_FIR, "lut", 0, &k) && k == &lsx_dsd_kernel_lut);
  /* "lut" names no modulator. */
  REQUIRE(lsx_dsd_kernel_select_features(LSX_DSD_SDM, "lut", all, &k) == -1 && !k);
  REQUIRE(lsx_dsd_kernel_select_sdm_rate_features("lut", all, 2822400, &k) == -1 && !k);
  REQUIRE(LSX_DSD_LUT_TAPS == 393 && LSX_DSD_LUT_FOLDED_STAGES == 3);
  /* Every profile's folded stages emit at native phase 4, which the single
   * generated table set serves. Memory: the P06 per-context bound plus the
   * edge continuation, as in test_decode.c (per channel a bit-history ring
   * of at most 262144 decisions and the end continuation, per context the
   * prediction work buffer), plus the lut's own per-channel start
   * continuation (the warm-up support, at most 9088 doubles). */
  {
    unsigned p, ch;
    for (r = 0; r < 5; ++r) for (p = 0; p < 2; ++p) for (ch = 1; ch <= 64; ch = ch * 2 + 1) {
      lsx_dsd_reconstruction *ctx = NULL;
      REQUIRE(lsx_dsd_reconstruction_create_kernel(natives[r], (lsx_dsd_decode)p, ch, "lut", &ctx) == SOX_DSD_OK);
      REQUIRE((ctx->info.delay_native_frames & 7u) == LSX_DSD_LUT_PHASE);
      REQUIRE(ctx->info.allocated_bytes > 0 &&
              ctx->info.allocated_bytes < 65536 + (size_t)ch * 8192 +
              3u * 1048576u + (size_t)ch * (131072u + 9088u * sizeof(double)));
      lsx_dsd_reconstruction_destroy(ctx);
    }
  }
  for (r = 0; r < LSX_DSD_LUT_TAPS; ++r)
    REQUIRE(lsx_dsd_coeff_lut_composite[r] == lsx_dsd_coeff_lut_composite[LSX_DSD_LUT_TAPS - 1 - r]);
}

/* Every allocation of a lut context can fail cleanly. */
static void allocation_failures(void)
{
  unsigned f, total;
  lsx_dsd_reconstruction *ctx = NULL;
  fault_at = 0;
  fault_calls = 0;
  REQUIRE(lsx_dsd_reconstruction_create_kernel(2822400, LSX_DSD_PROFILE_MASTERING, 6, "lut", &ctx) == SOX_DSD_OK);
  lsx_dsd_reconstruction_destroy(ctx);
  fault_at = ~0u; fault_calls = 0;
  REQUIRE(lsx_dsd_reconstruction_create_kernel(2822400, LSX_DSD_PROFILE_MASTERING, 6, "lut", &ctx) == SOX_DSD_OK);
  total = fault_calls;
  lsx_dsd_reconstruction_destroy(ctx);
  /* context, frame scratch, the edge continuation storage (history ring,
   * its linear copy, accumulators, end continuation, start continuation,
   * prediction work), lut state, its arena and its start continuation */
  REQUIRE(total == 11);
  for (f = 1; f <= total; ++f) {
    fault_at = f; fault_calls = 0; ctx = (lsx_dsd_reconstruction *)1;
    REQUIRE(lsx_dsd_reconstruction_create_kernel(2822400, LSX_DSD_PROFILE_MASTERING, 6, "lut", &ctx) == SOX_DSD_NUMERIC_ERROR);
    REQUIRE(ctx == NULL);
  }
  fault_at = 0;
}

int main(void)
{
  policy();
  allocation_failures();
  tail_kernels();
  invalid_prefix();
  public_decoder();
  lockstep_and_invariance();
  fprintf(stderr, "lut equivalence PASS (%lu assertions, %lu cases, worst |lut-scalar| %.3g)\n",
          checks, cases, worst);
  return 0;
}
