/* DSD zero-spill reference lane (OI-W2-02).
 *
 * The decoder's edge continuation changes decoded PCM only near the file
 * edges. A PCM effect whose arithmetic is not purely local (an FFT block
 * filter, a recursive filter) spreads that change, or the roundoff of it,
 * into the interior, so samples far from the edges could differ from the
 * pre-edge-fix (numeric-zero boundary) result.
 *
 * While a lane is open on a chain, every effect added to it is wrapped. The
 * stream between wrapped effects carries 2N interleaved channels per frame:
 * N continued words, then N reference words. The source (dsdpcm with a
 * paired decoder, or the input combiner with paired input decoders)
 * produces both. The reference words follow the pre-edge-fix computation
 * bit for bit; the continued words differ from them only within an
 * effect's derived influence zone, and take the reference word elsewhere.
 * The sink (output) or the encoder (pcmdsd) consumes the continued words
 * (the encoder pairs them with the reference words itself).
 *
 * Effect classes:
 * - double: the effect treats channels independently. One instance with
 *   2N channels processes both lanes, as sox processes any channel: per
 *   channel flows, random seeds, headroom multiplier and option storage
 *   behave as without the lane. A per-channel block or recursive effect
 *   then splices continued flow c against reference flow N + c: the
 *   continued word stays only within reach (FIR support, dft_filter) or
 *   within the settle length (recursive: the response has decayed by
 *   2^-64; owner decision 2026-12-28) of a differing input word.
 * - native: rate pairs its stages itself (literal FIR support).
 * - shadow: a channel-mixing effect (remix, channels, swap, ...); a second
 *   instance on the reference words. Its arithmetic is pointwise.
 * - pass: analysis only; the reference words pass through.
 * - unpaired: no pairing is derived for this effect (content-dependent
 *   timing, unbounded feedback, external code, shared option state). It
 *   processes the continued words and the reference words become a copy of
 *   them; this is reported, and later effects see no reference difference.
 *
 * Wrappers report the inner effect's N-channel signals, so chain planning
 * is unchanged. */
#include "sox_i.h"
#include "dsd.h"
#include <math.h>
#include <string.h>

int lsx_mcompand_lane_pairable(sox_effect_t const *);
void lsx_mcompand_lane_clone(sox_effect_t *);
void lsx_mcompand_lane_release(sox_effect_t *);
int lsx_mcompand_lane_settle(sox_effect_t const *,double *);
int lsx_centercut_lane_reach(sox_effect_t const *,double *);

typedef enum {LANE_SOURCE, LANE_SINK, LANE_ENCODER, LANE_PASS, LANE_NATIVE,
    LANE_DOUBLE, LANE_SHADOW, LANE_UNPAIRED} lane_class;
static char const * const lane_class_name[] =
    {"source", "sink", "encoder", "pass", "native", "double", "shadow", "unpaired"};

/* SPLICE_DELAY: exact (no splice), but the influence zone grows by the
 * effect's delay; reported for the zone, not used to splice. */
typedef enum {SPLICE_NONE, SPLICE_REACH, SPLICE_SETTLE, SPLICE_DELAY} lane_splice;
static char const * const lane_splice_name[] = {"", " reach", " settle", " delay"};

typedef struct {
  int64_t (*iv)[2];      /* differing input words, absolute [a, b), sorted */
  size_t n, cap;
  int64_t nin, nout;     /* words consumed / produced so far */
} lane_dirty;

typedef struct {
  lane_class cls;
  lane_splice splice;
  sox_effect_t *inner, *shadow; /* flow arrays (shadow: shadow class only) */
  size_t flows;          /* inner flows */
  int sink_unpaired;    /* reused sequence sink can also consume ordinary frames */
  unsigned ich, och;     /* lane width N (input, output) */
  double ahead;          /* input words after an output's time that it reads */
  double behind;         /* input words before it (FIR support or settle length) */
  lane_dirty *dirty;     /* per continued channel, or one per frame stream */
  size_t ndirty;
  size_t cap;            /* frames per buffer */
  sox_sample_t *a, *b, *c, *d; /* scratch, cap * 2N words each */
  lsx_dsdpcm_engine *engine;   /* source: decodes for all its flows */
  int engine_asked;
} lane_priv;

static sox_effects_chain_t *lane_chain;
static int lane_source; /* the lane's source effect is in the chain */

void lsx_dsd_lane_open(sox_effects_chain_t *chain) {lane_chain = chain; lane_source = 0;}
void lsx_dsd_lane_close(void) {lane_chain = NULL; lane_source = 0;}
int lsx_dsd_lane_is_open(sox_effects_chain_t const *chain)
{return chain && chain == lane_chain;}

static int in_list(char const *name, char const * const *list)
{
  for (; *list; ++list) if (!strcmp(name, *list)) return 1;
  return 0;
}

static lane_class classify(sox_effect_t const *effp, int first)
{
  char const *name = effp->handler.name;
  /* Channels independent; local arithmetic or a derived splice. */
  static char const * const doubled[] = {
    "vol", "gain", "trim", "pad", "fade", "repeat", "reverse",
    "norm", "upsample", "downsample", "contrast", "saturation", "dcshift", "echo",
    "echos", "chorus", "stretch", "overdrive",
    "allpass", "band", "bandpass", "bandreject", "bass", "treble",
    "equalizer", "highpass", "lowpass", "deemph", "riaa", "biquad", "phaser",
    "sinc", "fir", "firfit", "hilbert", "loudness", NULL};
  /* Channel mixing (pointwise), or joint channels with a derived settle
   * length (compand's envelope, reverb's stereo filter bank). */
  /* delay: its arguments are per channel, indexed by flow. */
  static char const * const mixing[] = {
    "remix", "channels", "swap", "oops", "earwax", "compand", "reverb", "delay", "tremolo", "centercut", NULL};
  /* Analysis only: output words are the input words. */
  static char const * const pass[] = {
    "stat", "stats", "noiseprof", "dsdstat", "spectrogram", NULL};
  if (first) return LANE_SOURCE;
  if (!strcmp(name, "output")) return LANE_SINK;
  if (!strcmp(name, "pcmdsd")) return LANE_ENCODER; /* ends the lane */
  if (!strcmp(name, "rate")) return LANE_NATIVE;
  if (!strcmp(name, "dither")) return lsx_dither_lane_local(effp) ? LANE_DOUBLE : LANE_UNPAIRED;
  if (!strcmp(name,"mcompand")) return lsx_mcompand_lane_pairable(effp)?LANE_SHADOW:LANE_UNPAIRED;
  if (!strcmp(name,"flanger")) return lsx_flanger_lane_pairable(effp)?LANE_SHADOW:LANE_UNPAIRED;
  if (in_list(name, doubled)) return LANE_DOUBLE;
  if (in_list(name, mixing)) return LANE_SHADOW;
  if (in_list(name, pass)) return LANE_PASS;
  return LANE_UNPAIRED;
}

/* ---- differing-word intervals (per continued channel) -------------------- */

static int dirty_add(lane_dirty *d, int64_t a, int64_t b)
{
  if (d->n && d->iv[d->n - 1][1] >= a) {
    if (b > d->iv[d->n - 1][1]) d->iv[d->n - 1][1] = b;
    return 1;
  }
  if (d->n == d->cap) {
    size_t cap = d->cap ? 2 * d->cap : 16;
    void *p = realloc(d->iv, cap * sizeof(*d->iv));
    if (!p) return 0;
    d->iv = p; d->cap = cap;
  }
  d->iv[d->n][0] = a; d->iv[d->n][1] = b; ++d->n;
  return 1;
}

static int dirty_scan(lane_dirty *d, const sox_sample_t *c,
    const sox_sample_t *r, size_t n)
{
  size_t i = 0;
  while (i < n) {
    size_t j;
    if (c[i] == r[i]) {++i; continue;}
    for (j = i + 1; j < n && c[j] != r[j]; ++j);
    if (!dirty_add(d, d->nin + (int64_t)i, d->nin + (int64_t)j)) return 0;
    i = j;
  }
  d->nin += (int64_t)n;
  return 1;
}

/* Output word J reads input words [J - behind, J + ahead] (rate ratio 1:
 * the splicing effects here do not change the rate). */
static int dirty_at(const lane_priv *p, const lane_dirty *d, int64_t J)
{
  size_t k;
  for (k = d->n; k--;) {
    if ((double)d->iv[k][1] - 1. + p->behind < (double)J) return 0;
    if ((double)d->iv[k][0] - p->ahead <= (double)J) return 1;
  }
  return 0;
}

static void splice(lane_priv *p, lane_dirty *d, sox_sample_t *co,
    const sox_sample_t *ro, size_t n)
{
  size_t j;
  for (j = 0; j < n; ++j)
    if (!dirty_at(p, d, d->nout + (int64_t)j)) co[j] = ro[j];
  d->nout += (int64_t)n;
}

/* ---- buffer layouts -------------------------------------------------------- */

/* interleaved (stride words per frame, channels off..off+ch) <-> planar */
static void deint(const sox_sample_t *in, size_t frames, unsigned ch,
    unsigned stride, unsigned off, sox_sample_t *planar, size_t cap)
{
  size_t i; unsigned c;
  for (c = 0; c < ch; ++c)
    for (i = 0; i < frames; ++i) planar[c * cap + i] = in[i * stride + off + c];
}
static void inter(const sox_sample_t *planar, size_t cap, size_t frames,
    unsigned ch, unsigned stride, unsigned off, sox_sample_t *out)
{
  size_t i; unsigned c;
  for (c = 0; c < ch; ++c)
    for (i = 0; i < frames; ++i) out[i * stride + off + c] = planar[c * cap + i];
}
/* interleaved, stride words per frame -> interleaved ch words per frame */
static void pick(const sox_sample_t *in, size_t frames, unsigned ch,
    unsigned stride, unsigned off, sox_sample_t *out)
{
  size_t i; unsigned c;
  for (i = 0; i < frames; ++i)
    for (c = 0; c < ch; ++c) out[i * ch + c] = in[i * stride + off + c];
}
static void place(const sox_sample_t *in, size_t frames, unsigned ch,
    unsigned stride, unsigned off, sox_sample_t *out)
{
  size_t i; unsigned c;
  for (i = 0; i < frames; ++i)
    for (c = 0; c < ch; ++c) out[i * stride + off + c] = in[i * ch + c];
}

/* ---- one step ---------------------------------------------------------------- */

static void sum_clips(sox_effect_t *effp, lane_priv *p)
{
  size_t f;
  effp->clips = 0;
  /* double class: only the continued flows count (and only those exist
   * for a multichannel instance, which counts all its channels) */
  for (f = 0; f < p->flows; ++f)
    if (!(p->cls == LANE_DOUBLE && p->flows > 1 && f >= p->ich))
      effp->clips += p->inner[f].clips;
}

static int call(sox_effect_t *e, const sox_sample_t *in, sox_sample_t *out,
    size_t *isamp, size_t *osamp)
{
  return in ? e->handler.flow(e, in, out, isamp, osamp) :
      e->handler.drain(e, out, osamp);
}

static int disagree(sox_effect_t *effp)
{
  lsx_fail("%s: reference lane flowed differently", effp->handler.name);
  return LSX_EFF_FATAL;
}

static int lane_step(sox_effect_t *effp, const sox_sample_t *ibuf,
    sox_sample_t *obuf, size_t *isamp, size_t *osamp)
{
  lane_priv *p = effp->priv;
  const int draining = ibuf == NULL;
  const unsigned N = p->ich, M = p->och;
  const unsigned istride = p->cls == LANE_SOURCE || (p->cls == LANE_SINK && p->sink_unpaired) ? N : 2 * N;
  const unsigned ostride = p->cls == LANE_ENCODER ? M : 2 * M;
  size_t in_frames = draining ? 0 : *isamp / istride;
  size_t out_frames = p->cls == LANE_SINK ? 0 : *osamp / ostride;
  size_t used = 0, made = 0, f;
  int st = SOX_SUCCESS;

  if (in_frames > p->cap) in_frames = p->cap;
  if (out_frames > p->cap) out_frames = p->cap;

  if (p->cls == LANE_SOURCE && !p->engine_asked) {
    /* Only now: the whole graph and the output have their memory. */
    p->engine_asked = 1;
    p->engine = lsx_dsdpcm_engine_create(p->inner, N, p->cap);
  }
  if (p->engine) {
    size_t ui = in_frames, uo = out_frames;
    st = lsx_dsdpcm_engine_flow(p->engine, ibuf, obuf, &ui, &uo);
    if (st == LSX_EFF_FATAL) return st;
    used = ui; made = uo;
  } else if (p->cls == LANE_DOUBLE && p->flows == 1) {
    /* one multichannel instance over all 2N lane channels */
    size_t ui = in_frames * 2 * N, uo = out_frames * 2 * M;
    st = call(&p->inner[0], draining ? NULL : ibuf, obuf, &ui, &uo);
    if (st == LSX_EFF_FATAL) return st;
    if (ui % (2 * N) || uo % (2 * M)) return disagree(effp);
    used = ui / (2 * N); made = uo / (2 * M);
  } else if (p->flows == 1 && p->cls != LANE_SOURCE && p->cls != LANE_ENCODER &&
      p->cls != LANE_NATIVE) {
    /* multichannel (or mono) inner on N lane channels: sink, pass, shadow,
     * unpaired; a source, encoder or rate flow (N = 1) takes the per-flow path */
    size_t ui = in_frames * N, uo = out_frames * M;
    if (!draining) pick(ibuf, in_frames, N, istride, 0, p->a);
    st = call(&p->inner[0], draining ? NULL : p->a, p->c, &ui, &uo);
    if (st == LSX_EFF_FATAL) return st;
    if (ui % N || (p->cls != LANE_SINK && uo % M)) return disagree(effp);
    used = ui / N; made = p->cls == LANE_SINK ? 0 : uo / M;
    if (p->cls == LANE_SINK) {
      *isamp = used * istride; *osamp = 0;
      sum_clips(effp, p);
      return st;
    }
    place(p->c, made, M, ostride, 0, obuf);
    if (p->cls == LANE_SHADOW) {
      size_t ui2 = in_frames * N, uo2 = out_frames * M;
      int st2;
      if (!draining) pick(ibuf, in_frames, N, istride, N, p->b);
      if (!strcmp(p->inner[0].handler.name,"tremolo")) lsx_tremolo_lane_gain(&p->inner[0],&p->shadow[0]);
      st2 = call(&p->shadow[0], draining ? NULL : p->b, p->d, &ui2, &uo2);
      if (st2 == LSX_EFF_FATAL) return st2;
      if (st2 != st || ui2 != ui || uo2 != uo) return disagree(effp);
      if (p->dirty) {
        /* a frame differs where any of its words differ */
        lane_dirty *d = &p->dirty[0];
        size_t i, j;
        if (!draining) {
          for (i = 0; i < used; ++i) {
            int x = 0;
            for (j = 0; j < N; ++j) x |= p->a[i * N + j] != p->b[i * N + j];
            if (x && !dirty_add(d, d->nin + (int64_t)i, d->nin + (int64_t)i + 1))
              return LSX_EFF_FATAL;
          }
          d->nin += (int64_t)used;
        }
        for (i = 0; i < made; ++i)
          if (!dirty_at(p, d, d->nout + (int64_t)i))
            memcpy(p->c + i * M, p->d + i * M, M * sizeof(*p->c));
        d->nout += (int64_t)made;
        place(p->c, made, M, ostride, 0, obuf);
      }
      place(p->d, made, M, ostride, M, obuf);
    } else if (p->cls == LANE_PASS) {
      if (draining ? made != 0 : (made != used || N != M)) return disagree(effp);
      if (made) {
        pick(ibuf, made, N, istride, N, p->b);
        place(p->b, made, M, ostride, M, obuf);
      }
    } else /* unpaired: the reference words become the continued words */
      place(p->c, made, M, ostride, M, obuf);
  } else {
    /* one flow per channel: N flows, or 2N for the double class */
    const size_t nf = p->flows;
    size_t first_used = 0, first_made = 0;
    if (nf != (p->cls == LANE_DOUBLE ? 2 * (size_t)N : N) || N != M)
      return disagree(effp);
    if (!draining) {
      if (p->cls == LANE_SOURCE) deint(ibuf, in_frames, N, istride, 0, p->a, p->cap);
      else deint(ibuf, in_frames, 2 * N, istride, 0, p->a, p->cap);
    }
    for (f = 0; f < nf; ++f) {
      size_t ui = in_frames, uo = out_frames;
      sox_sample_t *ai = p->a + f * p->cap, *ci = p->c + f * p->cap;
      int s;
      if (p->cls == LANE_SOURCE)
        s = draining ? lsx_dsdpcm_drain_lane(&p->inner[f], ci, p->d + f * p->cap, &uo) :
            lsx_dsdpcm_flow_lane(&p->inner[f], ai, ci, p->d + f * p->cap, &ui, &uo);
      else if (p->cls == LANE_ENCODER)
        s = draining ? lsx_pcmdsd_drain(&p->inner[f], ci, &uo) :
            lsx_pcmdsd_flow_lane(&p->inner[f], ai, p->a + (N + f) * p->cap, ci, &ui, &uo);
      else if (p->cls == LANE_NATIVE)
        s = draining ? lsx_rate_drain_lane(&p->inner[f], p->d + f * p->cap, ci, &uo) :
            lsx_rate_flow_lane(&p->inner[f], p->a + (N + f) * p->cap, ai,
                p->d + f * p->cap, ci, &ui, &uo);
      else {
        s = call(&p->inner[f], draining ? NULL : ai, ci, &ui, &uo);
        if (s != LSX_EFF_FATAL && p->cls == LANE_SHADOW) {
          size_t ui2 = in_frames, uo2 = out_frames;
          int s2 = call(&p->shadow[f], draining ? NULL : p->a + (N + f) * p->cap,
              p->d + f * p->cap, &ui2, &uo2);
          if (s2 == LSX_EFF_FATAL) return s2;
          if (s2 != s || ui2 != ui || uo2 != uo) return disagree(effp);
        }
      }
      if (s == LSX_EFF_FATAL) return s;
      if (f && (ui != first_used || uo != first_made || s != st)) return disagree(effp);
      if (!f) {first_used = ui; first_made = uo; st = s;}
    }
    used = first_used; made = first_made;
    if ((p->cls == LANE_DOUBLE || p->cls == LANE_SHADOW) && p->dirty)
      for (f = 0; f < N; ++f) {
        /* reference output: flow N + f (double) or the shadow's flow f */
        sox_sample_t *ro = p->cls == LANE_DOUBLE ? p->c + (N + f) * p->cap : p->d + f * p->cap;
        if (!draining && !dirty_scan(&p->dirty[f], p->a + f * p->cap,
                p->a + (N + f) * p->cap, used)) return LSX_EFF_FATAL;
        splice(p, &p->dirty[f], p->c + f * p->cap, ro, made);
      }
    switch (p->cls) {
    case LANE_DOUBLE:
      inter(p->c, p->cap, made, 2 * M, 2 * M, 0, obuf);
      break;
    case LANE_ENCODER:
      inter(p->c, p->cap, made, M, M, 0, obuf);
      break;
    case LANE_SOURCE: case LANE_NATIVE: case LANE_SHADOW:
      inter(p->c, p->cap, made, M, 2 * M, 0, obuf);
      inter(p->d, p->cap, made, M, 2 * M, M, obuf);
      break;
    case LANE_PASS:
      if (draining ? made != 0 : made != used) return disagree(effp);
      inter(p->c, p->cap, made, M, 2 * M, 0, obuf);
      inter(p->a + N * p->cap, p->cap, made, M, 2 * M, M, obuf);
      break;
    default: /* unpaired */
      inter(p->c, p->cap, made, M, 2 * M, 0, obuf);
      inter(p->c, p->cap, made, M, 2 * M, M, obuf);
      break;
    }
  }
  if (!draining) *isamp = used * istride;
  *osamp = made * ostride;
  sum_clips(effp, p);
  return st;
}

static int lane_flow(sox_effect_t *effp, const sox_sample_t *ibuf,
    sox_sample_t *obuf, size_t *isamp, size_t *osamp)
{
  return lane_step(effp, ibuf, obuf, isamp, osamp);
}

static int lane_drain(sox_effect_t *effp, sox_sample_t *obuf, size_t *osamp)
{
  lane_priv *p = effp->priv;
  size_t none = 0;
  if (p->cls == LANE_SINK) {*osamp = 0; return SOX_EOF;}
  return lane_step(effp, NULL, obuf, &none, osamp);
}

static int lane_stop(sox_effect_t *effp)
{
  lane_priv *p = effp->priv;
  size_t f;
  lsx_dsdpcm_engine_destroy(p->engine);
  p->engine = NULL;
  for (f = 0; f < p->flows; ++f) {
    p->inner[f].handler.stop(&p->inner[f]);
    if (p->shadow) p->shadow[f].handler.stop(&p->shadow[f]);
  }
  sum_clips(effp, p);
  return SOX_SUCCESS;
}

/* Stop and release a flow array without its kill: the options parsed
 * before start are shared with another instance that is killed once. */
static void drop_flows(sox_effect_t *a)
{
  size_t f, n = a[0].flows ? a[0].flows : 1;
  for (f = 0; f < n; ++f) {
    a[f].handler.stop(&a[f]);
    free(a[f].priv);
  }
  free(a[0].obuf);
  free(a);
}

static void lane_free(lane_priv *p)
{
  size_t f;
  if (p->inner) {
    p->inner[0].handler.kill(&p->inner[0]); /* once, as sox_delete_effect */
    for (f = 0; f < p->flows; ++f) free(p->inner[f].priv);
    free(p->inner);
  }
  if (p->shadow) {
    /* The shadow shares the options parsed before start (as extra flows
     * do); its per-flow state was released by stop. compand's envelope
     * array was cloned for it. */
    if (!strcmp(p->shadow[0].handler.name, "compand")) lsx_compand_lane_release(&p->shadow[0]);
    if (!strcmp(p->shadow[0].handler.name, "mcompand")) lsx_mcompand_lane_release(&p->shadow[0]);
    for (f = 0; f < p->flows; ++f) free(p->shadow[f].priv);
    free(p->shadow);
  }
  if (p->dirty) {
    for (f = 0; f < p->ndirty; ++f) free(p->dirty[f].iv);
    free(p->dirty);
  }
  free(p->a); free(p->b); free(p->c); free(p->d);
}

static int lane_kill(sox_effect_t *effp)
{
  if (effp->priv) lane_free(effp->priv);
  return SOX_SUCCESS;
}

static int lane_start(sox_effect_t *effp UNUSED) {return SOX_SUCCESS;}

/* Recursive and block effects with a derived pairing, per channel flow. */
static lane_splice derive_splice(sox_effect_t const *e, double *ahead, double *behind)
{
  double s;
  int flanger=lsx_flanger_lane_reach(e,behind);
  if(flanger) {*ahead=0.;return flanger==1?SPLICE_REACH:SPLICE_SETTLE;}
  if (lsx_centercut_lane_reach(e,&s)) {*ahead=*behind=s;return SPLICE_REACH;}
  if (lsx_mcompand_lane_settle(e,&s)) {*ahead=0.;*behind=s;return SPLICE_SETTLE;}
  if (lsx_compand_settle(e, ahead, behind)) return SPLICE_SETTLE;
  if (lsx_biquad_settle(e, &s) || lsx_phaser_settle(e, &s) || lsx_reverb_settle(e, &s)) {
    *ahead = 0.; *behind = s; return SPLICE_SETTLE;
  }
  if (!strcmp(e->handler.name, "overdrive")) {
    /* DC blocker y = x - x1 + .995 y1: 2^-64 after ceil(64 ln 2 / -ln .995) */
    *ahead = 0.; *behind = ceil(64. * M_LN2 / -log(.995)) + 3.;
    return SPLICE_SETTLE;
  }
  if (lsx_dft_filter_reach(e, ahead, behind)) {*ahead += 1.; *behind += 1.; return SPLICE_REACH;}
  if (lsx_echo_lane_reach(e, behind) || lsx_echos_lane_reach(e, behind) ||
      lsx_chorus_lane_reach(e, behind)) {*ahead = 0.; return SPLICE_DELAY;}
  return SPLICE_NONE;
}

/* Wrap effp if a lane is open on chain. Returns nonzero when handled, with
 * the sox_add_effect result in *result. */
int lsx_dsd_lane_wrap(sox_effects_chain_t *chain, sox_effect_t *effp,
    sox_signalinfo_t *in, sox_signalinfo_t const *out, int *result)
{
  sox_effect_t *proto = NULL, *inner = NULL, *shadow = NULL, *wrap;
  sox_signalinfo_t in0, in2;
  lane_priv *p;
  lane_class cls;
  lane_splice spl = SPLICE_NONE;
  double ahead = 0., behind = 0.;
  const sox_int32_t g_before = sox_globals.ranqd1;
  size_t f, words;
  int ret;
  if (!lsx_dsd_lane_is_open(chain)) return 0;
  /* The input combiner with per-input decoders emits lane frames itself
   * (sox_ng.c): it joins the chain as is, as the lane's source. */
  if (!lane_source && !strcmp(effp->handler.name, "input")) {
    sox_effect_t *array = NULL;
    lane_source = 1;
    ret = lsx_effect_instantiate(chain, effp, in, out, &array);
    if (ret == SOX_SUCCESS) lsx_effects_chain_append(chain, array);
    *result = ret == SOX_EFF_NULL ? SOX_SUCCESS : ret;
    lsx_debug("DSD zero-spill lane: input source");
    return 1;
  }
  cls = classify(effp, !lane_source);
  lane_source = 1;
  in0 = *in;
  if (cls == LANE_SOURCE) {
    if (strcmp(effp->handler.name, "dsdpcm")) {
      lsx_fail("lane: the first lane effect must be dsdpcm, not %s", effp->handler.name);
      *result = SOX_EOF; return 1;
    }
    lsx_dsdpcm_enable_lane(effp);
  }
  if (cls == LANE_ENCODER) lsx_pcmdsd_enable_lane(effp);
  if (cls == LANE_DOUBLE && (!strcmp(effp->handler.name, "gain") ||
        !strcmp(effp->handler.name, "norm")))
    lsx_gain_enable_lane(effp, in0.channels);
  if (cls == LANE_DOUBLE && !strcmp(effp->handler.name, "vol"))
    lsx_vol_enable_lane(effp, in0.channels);
  if (cls == LANE_DOUBLE && !strcmp(effp->handler.name, "dcshift"))
    lsx_dcshift_enable_lane(effp, in0.channels);
  if (cls == LANE_DOUBLE && !strcmp(effp->handler.name, "echo"))
    lsx_echo_enable_lane(effp, in0.channels);
  if (cls == LANE_DOUBLE && !strcmp(effp->handler.name, "dither"))
    lsx_dither_enable_lane(effp, in0.channels);
  if (cls == LANE_SHADOW) {
    /* The shadow is a pristine copy of the options-parsed effect. */
    proto = lsx_malloc(sizeof(*proto));
    *proto = *effp;
    proto->priv = lsx_memdup(effp->priv, effp->handler.priv_size);
    if (!strcmp(effp->handler.name, "compand")) lsx_compand_lane_clone(proto);
    if (!strcmp(effp->handler.name, "mcompand")) lsx_mcompand_lane_clone(proto);
  }
  if (cls == LANE_DOUBLE) {
    /* one instance over 2N channels; the caller still sees N */
    in2 = in0;
    in2.channels = 2 * in0.channels;
    if (in2.length != SOX_UNKNOWN_LEN && in2.length != SOX_UNSPEC) in2.length *= 2;
    ret = lsx_effect_instantiate(chain, effp, &in2, out, &inner);
    if (ret == SOX_SUCCESS) {
      if (inner[0].in_signal.channels != in2.channels ||
          inner[0].out_signal.channels != in2.channels ||
          (inner[0].flows != 1 && inner[0].flows != in2.channels)) {
        lsx_fail("%s: lane instance changed its channel layout", effp->handler.name);
        sox_delete_effect(inner);
        *result = SOX_EOF; return 1;
      }
      *in = in2;
      in->channels /= 2;
      if (in->length != SOX_UNKNOWN_LEN && in->length != SOX_UNSPEC) in->length /= 2;
    }
  } else ret = lsx_effect_instantiate(chain, effp, in, out, &inner);
  if (ret == SOX_EFF_NULL || ret != SOX_SUCCESS) {
    if (proto) {
      if (!strcmp(proto->handler.name, "compand")) lsx_compand_lane_release(proto);
      if (!strcmp(proto->handler.name, "mcompand")) lsx_mcompand_lane_release(proto);
      free(proto->priv); free(proto);
    }
    *result = ret == SOX_EFF_NULL ? SOX_SUCCESS : ret;
    return 1;
  }
  if (cls == LANE_SHADOW) {
    /* Same random-generator state at both starts, and the generator left
     * where the single instance leaves it. */
    sox_signalinfo_t in1 = in0;
    const sox_int32_t g_after = sox_globals.ranqd1;
    in1.mult = NULL; /* the guard multiplier belongs to the inner effect */
    sox_globals.ranqd1 = g_before;
    ret = lsx_effect_instantiate(chain, proto, &in1, out, &shadow);
    sox_globals.ranqd1 = g_after;
    if (ret != SOX_SUCCESS || shadow[0].flows != inner[0].flows ||
        in1.channels != in->channels || in1.rate != in->rate) {
      /* Not reached with identical options and signal. The options are
       * shared with the inner instance: release them once, through it.
       * (A start failure or "no effect" of the shadow has already freed
       * or killed its copy; then the inner instance is not killed again.) */
      lsx_fail("%s: reference lane instance did not start like the effect",
          effp->handler.name);
      if (ret == SOX_SUCCESS) {drop_flows(shadow); sox_delete_effect(inner);}
      else {
        if (ret == SOX_EFF_NULL) free(proto);
        drop_flows(inner);
      }
      *result = SOX_EOF; return 1;
    }
    free(proto); /* the flow array holds its own copy */
  }
  if ((cls == LANE_DOUBLE && inner[0].flows > 1) || cls == LANE_SHADOW)
    spl = derive_splice(&inner[0], &ahead, &behind);
  if ((cls == LANE_NATIVE || cls == LANE_SOURCE || cls == LANE_ENCODER) &&
      inner[0].flows != in0.channels) {
    lsx_fail("%s: lane needs one flow per channel", effp->handler.name);
    sox_delete_effect(inner);
    *result = SOX_EOF; return 1;
  }
  if (cls == LANE_UNPAIRED)
    lsx_report("DSD zero-spill: %s is not paired; after it the output may differ from "
        "the pre-edge-fix result outside the edge zone", effp->handler.name);

  p = lsx_calloc(1, sizeof(*p));
  p->cls = cls;
  p->splice = spl;
  p->ahead = ahead; p->behind = behind;
  p->inner = inner; p->shadow = shadow;
  p->flows = inner[0].flows;
  p->ich = in0.channels;
  p->och = in->channels;
  p->cap = sox_globals.bufsiz;
  words = p->cap * 2 * (size_t)(p->ich > p->och ? p->ich : p->och);
  p->a = lsx_calloc(words, sizeof(sox_sample_t));
  p->b = lsx_calloc(words, sizeof(sox_sample_t));
  p->c = lsx_calloc(words, sizeof(sox_sample_t));
  p->d = lsx_calloc(words, sizeof(sox_sample_t));
  if (spl == SPLICE_REACH || spl == SPLICE_SETTLE) {
    /* frames of a multichannel shadow pair; else per continued channel */
    p->ndirty = cls == LANE_SHADOW && p->flows == 1 ? 1 : p->ich;
    p->dirty = lsx_calloc(p->ndirty, sizeof(*p->dirty));
  }
  lsx_debug("DSD zero-spill lane: %s %s%s (flows=%lu ahead=%.6g tail=%.6g rate=%.17g)",
      effp->handler.name, lane_class_name[cls], lane_splice_name[spl],
      (unsigned long)p->flows, p->ahead, p->behind, in0.rate);

  wrap = lsx_calloc(1, sizeof(*wrap));
  *wrap = inner[0];
  wrap->in_signal = in0;
  wrap->out_signal = *in;
  wrap->handler = inner[0].handler;
  wrap->handler.flags |= SOX_EFF_MCHAN;
  wrap->handler.getopts = NULL;
  wrap->handler.start = lane_start;
  wrap->handler.flow = lane_flow;
  wrap->handler.drain = lane_drain;
  wrap->handler.stop = lane_stop;
  wrap->handler.kill = lane_kill;
  wrap->handler.priv_size = sizeof(*p);
  wrap->flows = 1; wrap->flow = 0;
  wrap->priv = p;
  wrap->obuf = NULL; wrap->obeg = wrap->oend = 0;
  wrap->clips = 0;
  wrap->imin = 0;
  for (f = 0; f < p->flows; ++f)
    if (inner[f].imin) wrap->imin = inner[f].imin * (p->flows == 1 ? (cls == LANE_DOUBLE ? 1 : 2) : 2 * p->ich);
  lsx_effects_chain_append(chain, wrap);
  /* After the encoder the stream is native DSD: no reference words. */
  if (cls == LANE_ENCODER) lsx_dsd_lane_close();
  *result = SOX_SUCCESS;
  return 1;
}


/* The output writer survives a sequence reset. Never instantiate a second
 * writer: wrap the already-started sink when a later segment first needs a
 * lane, then switch its input stride on subsequent segments. */
int lsx_dsd_lane_reuse_sink(sox_effects_chain_t *chain,sox_effect_t **saved,
    sox_signalinfo_t const *signal)
{
  sox_effect_t *e=*saved;
  lane_priv *p;
  int paired=lsx_dsd_lane_is_open(chain);
  if(e->handler.flow==lane_flow) {
    p=e->priv;
    if(p->cls!=LANE_SINK || p->ich!=signal->channels)return 0;
  } else {
    sox_effect_t *wrap;
    size_t words;
    if(!paired)return 1;
    if(strcmp(e->handler.name,"output") || e->flows!=1 ||
       e->in_signal.channels!=signal->channels)return 0;
    p=lsx_calloc(1,sizeof(*p));
    p->cls=LANE_SINK;p->inner=e;p->flows=1;
    p->ich=p->och=signal->channels;p->cap=sox_globals.bufsiz;
    words=p->cap*2*(size_t)p->ich;
    p->a=lsx_calloc(words,sizeof(*p->a));
    p->c=lsx_calloc(words,sizeof(*p->c));
    wrap=lsx_malloc(sizeof(*wrap));*wrap=*e;
    wrap->handler.flow=lane_flow;wrap->handler.drain=lane_drain;
    wrap->handler.start=lane_start;wrap->handler.stop=lane_stop;
    wrap->handler.kill=lane_kill;wrap->handler.priv_size=sizeof(*p);
    wrap->priv=p;
    e->obuf=NULL;e->obeg=e->oend=0;
    *saved=e=wrap;
  }
  p->sink_unpaired=!paired;
  e->in_signal=*signal;
  p->inner[0].in_signal=*signal;
  if(p->inner[0].handler.start(&p->inner[0])!=SOX_SUCCESS)return 0;
  if(paired)lsx_debug("DSD zero-spill lane: output sink (reused sequence writer)");
  return 1;
}
