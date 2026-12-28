/* DSD zero-spill reference lane (OI-W2-02).
 *
 * The decoder's edge continuation changes decoded PCM only near the file
 * edges. A PCM effect whose arithmetic is not purely local (an FFT block
 * filter such as rate) spreads the roundoff of that change over a whole
 * block, so samples far from the edges could differ from the pre-edge-fix
 * (numeric-zero boundary) result in the last bit.
 *
 * While a lane is open on a chain, every effect added to it is wrapped. The
 * stream between wrapped effects carries 2N interleaved channels per frame:
 * N continued words, then N reference words. The source (dsdpcm) produces
 * both from a paired decoder. Each wrapped effect runs a second, identically
 * configured instance (the shadow) on the reference words. The reference
 * words are therefore the pre-edge-fix computation, bit for bit.
 *
 * Effects with local, deterministic arithmetic (pointwise, direct-form FIR,
 * index operations) need nothing more: where the inputs agree, the outputs
 * agree. A finite-reach effect with block arithmetic (rate) splices: a
 * continued output keeps its own word only where a continued input word that
 * differs from its reference lies within the effect's reach; elsewhere it
 * takes the reference word. The sink (output) writes the continued words.
 *
 * The lane never changes the declared signal: wrappers report the inner
 * effect's N-channel signals, so chain planning is unchanged. */
#include "sox_i.h"
#include "dsd.h"
#include <math.h>
#include <string.h>

typedef enum {LANE_SOURCE, LANE_SINK, LANE_ENCODER, LANE_PASS, LANE_EXACT,
    LANE_NATIVE, LANE_REACH, LANE_SETTLE, LANE_UNSPLICED} lane_class;

static char const * const lane_class_name[] =
    {"source", "sink", "encoder", "pass", "exact", "native", "reach", "settle",
     "unspliced"};

typedef struct {
  int64_t (*iv)[2];      /* differing input words, absolute [a, b), sorted */
  size_t n, cap;
  int64_t nin, nout;     /* words consumed / produced so far */
  int tail_marked;
} lane_dirty;

typedef struct {
  lane_class cls;
  sox_effect_t *inner, *shadow; /* flow arrays (shadow: NULL for source/sink) */
  size_t flows;
  unsigned ich, och;
  double ratio;          /* output words per input word (reach, settle) */
  double reach;          /* input words before an output that it reads (lookahead) */
  double tail;           /* input words after an output that it reads (FIR
                            reach, or the settle length of a recursive effect) */
  double window;         /* edge-predictor window, input words (reach class) */
  lane_dirty *dirty;     /* per flow, reach class */
  size_t cap;            /* words per planar buffer */
  sox_sample_t *ci, *ri, *co, *ro; /* planar [flow * cap + i] or interleaved */
} lane_priv;

static sox_effects_chain_t *lane_chain;
static int lane_source; /* the lane's source effect is in the chain */

void lsx_dsd_lane_open(sox_effects_chain_t *chain) {lane_chain = chain; lane_source = 0;}
void lsx_dsd_lane_close(void) {lane_chain = NULL; lane_source = 0;}
int lsx_dsd_lane_is_open(sox_effects_chain_t const *chain)
{return chain && chain == lane_chain;}

static lane_class classify(char const *name, int first)
{
  static char const * const exact[] = {
    "gain", "vol", "remix", "channels", "swap", "oops", "dcshift",
    "overdrive", "contrast", "trim", "pad", "delay", "fade", "repeat",
    "reverse", "upsample", "downsample", "dither", "earwax", "tremolo", NULL};
  /* Analysis only: output words are the input words. */
  static char const * const pass[] = {
    "stat", "stats", "noiseprof", "dsdstat", "spectrogram", NULL};
  size_t i;
  if (first) return LANE_SOURCE;
  if (!strcmp(name, "output")) return LANE_SINK;
  if (!strcmp(name, "pcmdsd")) return LANE_ENCODER; /* ends the lane */
  for (i = 0; pass[i]; ++i) if (!strcmp(name, pass[i])) return LANE_PASS;
  if (!strcmp(name, "rate")) return LANE_NATIVE;
  for (i = 0; exact[i]; ++i) if (!strcmp(name, exact[i])) return LANE_EXACT;
  return LANE_UNSPLICED;
}

/* ---- differing-word intervals ------------------------------------------ */

static int dirty_room(lane_dirty *d)
{
  if (d->n == d->cap) {
    size_t cap = d->cap ? 2 * d->cap : 16;
    void *p = realloc(d->iv, cap * sizeof(*d->iv));
    if (!p) return 0;
    d->iv = p; d->cap = cap;
  }
  return 1;
}

static int dirty_add(lane_dirty *d, int64_t a, int64_t b)
{
  if (d->n && d->iv[d->n - 1][1] >= a) {
    if (b > d->iv[d->n - 1][1]) d->iv[d->n - 1][1] = b;
    return 1;
  }
  if (!dirty_room(d)) return 0;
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
  return 1;
}

/* Output word at absolute index J depends on input times
 * [J / ratio - tail, J / ratio + reach]. */
static int dirty_at(const lane_priv *p, const lane_dirty *d, int64_t J)
{
  const double t = (double)J / p->ratio;
  size_t k;
  for (k = d->n; k--;) {
    if ((double)d->iv[k][1] - 1. + p->tail < t) return 0;
    if ((double)d->iv[k][0] - p->reach <= t) return 1;
  }
  return 0;
}

static void splice(lane_priv *p, size_t f, sox_sample_t *co,
    const sox_sample_t *ro, size_t n)
{
  lane_dirty *d = &p->dirty[f];
  size_t j;
  for (j = 0; j < n; ++j)
    if (!dirty_at(p, d, d->nout + (int64_t)j)) co[j] = ro[j];
  d->nout += (int64_t)n;
}

/* An edge predictor (rate's LPC extension) derives words outside the
 * stream from a window of input words; a differing word anywhere in that
 * window makes the extension differ. Mark the extension as differing. */
static int dirty_head_window(lane_priv *p, lane_dirty *d)
{
  if (p->window <= 0. || !d->n || d->iv[0][0] < 0 ||
      (double)d->iv[0][0] >= p->window) return 1;
  if (!dirty_room(d)) return 0;
  memmove(d->iv + 1, d->iv, d->n * sizeof(*d->iv));
  d->iv[0][0] = -1; d->iv[0][1] = 0; ++d->n;
  if (d->n > 1 && d->iv[1][0] <= 0) { /* merge */
    d->iv[0][1] = d->iv[1][1];
    memmove(d->iv + 1, d->iv + 2, (d->n - 2) * sizeof(*d->iv));
    --d->n;
  }
  return 1;
}

static int dirty_tail_window(lane_priv *p, lane_dirty *d)
{
  if (d->tail_marked || p->window <= 0. || !d->n) return 1;
  d->tail_marked = 1;
  if ((double)d->iv[d->n - 1][1] <= (double)d->nin - p->window) return 1;
  return dirty_add(d, d->nin, d->nin + 1);
}

/* ---- buffers ------------------------------------------------------------ */

static void deint(const sox_sample_t *in, size_t frames, unsigned ch,
    unsigned stride, unsigned off, sox_sample_t *planar, size_t cap)
{
  size_t i; unsigned c;
  for (c = 0; c < ch; ++c)
    for (i = 0; i < frames; ++i)
      planar[c * cap + i] = in[i * stride + off + c];
}

static void inter(const sox_sample_t *planar, size_t cap, size_t frames,
    unsigned ch, unsigned stride, unsigned off, sox_sample_t *out)
{
  size_t i; unsigned c;
  for (c = 0; c < ch; ++c)
    for (i = 0; i < frames; ++i)
      out[i * stride + off + c] = planar[c * cap + i];
}

/* Interleaved N-channel views for an MCHAN inner effect. */
static void lane_to_il(const sox_sample_t *in, size_t frames, unsigned ch,
    unsigned off, sox_sample_t *il)
{
  size_t i; unsigned c;
  for (i = 0; i < frames; ++i)
    for (c = 0; c < ch; ++c) il[i * ch + c] = in[i * 2 * ch + off + c];
}

static void il_to_lane(const sox_sample_t *il, size_t frames, unsigned ch,
    unsigned off, sox_sample_t *out)
{
  size_t i; unsigned c;
  for (i = 0; i < frames; ++i)
    for (c = 0; c < ch; ++c) out[i * 2 * ch + off + c] = il[i * ch + c];
}

/* ---- running one lane step --------------------------------------------- */

static void sum_clips(sox_effect_t *effp, lane_priv *p)
{
  size_t f;
  effp->clips = 0;
  for (f = 0; f < p->flows; ++f) effp->clips += p->inner[f].clips;
}

/* Call flow (in != NULL) or drain (in == NULL) on one flow instance. */
static int call(sox_effect_t *e, const sox_sample_t *in, sox_sample_t *out,
    size_t *isamp, size_t *osamp)
{
  return in ? e->handler.flow(e, in, out, isamp, osamp) :
      e->handler.drain(e, out, osamp);
}

static int lane_step(sox_effect_t *effp, const sox_sample_t *ibuf,
    sox_sample_t *obuf, size_t *isamp, size_t *osamp)
{
  lane_priv *p = effp->priv;
  const int draining = ibuf == NULL;
  const unsigned ich = p->ich, och = p->och;
  const unsigned istride = p->cls == LANE_SOURCE ? ich : 2 * ich;
  size_t in_frames = draining ? 0 : *isamp / istride;
  const unsigned ostride = p->cls == LANE_ENCODER ? och : 2 * och;
  size_t out_frames = *osamp / (p->cls == LANE_SINK ? 1 : ostride);
  size_t used = 0, made = 0, f;
  int st = SOX_SUCCESS, st2;

  if (p->cls != LANE_SINK && out_frames > p->cap) out_frames = p->cap;
  if (in_frames > p->cap) in_frames = p->cap;
  if (p->cls == LANE_SINK) out_frames = 0;

  if (p->flows == 1) { /* MCHAN inner: interleaved lanes */
    size_t ui = in_frames * ich, uo = out_frames * och, ui2, uo2;
    if (p->cls == LANE_SOURCE) {lsx_fail("lane: multichannel source"); return LSX_EFF_FATAL;}
    if (!draining) lane_to_il(ibuf, in_frames, ich, 0, p->ci);
    st = call(&p->inner[0], draining ? NULL : p->ci, p->co, &ui, &uo);
    if (st == LSX_EFF_FATAL) return st;
    if (p->cls == LANE_SINK) {
      *isamp = ui / ich * istride; *osamp = 0;
      sum_clips(effp, p);
      return st;
    }
    if (p->cls == LANE_PASS) {
      if (draining ? uo != 0 : (uo != ui || ich != och)) {
        lsx_fail("%s: analysis effect changed its stream", effp->handler.name);
        return LSX_EFF_FATAL;
      }
      used = made = ui / ich;
      il_to_lane(p->co, made, och, 0, obuf);
      {
        size_t i; unsigned c;
        for (i = 0; i < made; ++i)
          for (c = 0; c < och; ++c) obuf[i * 2 * och + och + c] = ibuf[i * 2 * ich + ich + c];
      }
      *isamp = used * istride; *osamp = made * 2 * och;
      sum_clips(effp, p);
      return st;
    }
    ui2 = in_frames * ich; uo2 = out_frames * och;
    if (!draining) lane_to_il(ibuf, in_frames, ich, ich, p->ri);
    st2 = call(&p->shadow[0], draining ? NULL : p->ri, p->ro, &ui2, &uo2);
    if (st2 == LSX_EFF_FATAL) return st2;
    if (st2 != st || ui2 != ui || uo2 != uo || ui % ich || uo % och) {
      lsx_fail("%s: reference lane flowed differently", effp->handler.name);
      return LSX_EFF_FATAL;
    }
    used = ui / ich; made = uo / och;
    il_to_lane(p->co, made, och, 0, obuf);
    il_to_lane(p->ro, made, och, och, obuf);
  } else { /* one flow per channel */
    size_t first_used = 0, first_made = 0;
    if (p->flows != ich || ich != och) {lsx_fail("lane: channel layout"); return LSX_EFF_FATAL;}
    if (!draining) {
      deint(ibuf, in_frames, ich, istride, 0, p->ci, p->cap);
      if (p->cls != LANE_SOURCE) deint(ibuf, in_frames, ich, istride, ich, p->ri, p->cap);
    }
    for (f = 0; f < p->flows; ++f) {
      size_t ui = in_frames, uo = out_frames, ui2 = in_frames, uo2 = out_frames;
      sox_sample_t *ci = p->ci + f * p->cap, *ri = p->ri + f * p->cap;
      sox_sample_t *co = p->co + f * p->cap, *ro = p->ro + f * p->cap;
      int s, s2;
      if (p->cls == LANE_SOURCE) {
        s = draining ? lsx_dsdpcm_drain_lane(&p->inner[f], co, ro, &uo) :
            lsx_dsdpcm_flow_lane(&p->inner[f], ci, co, ro, &ui, &uo);
        s2 = s; ui2 = ui; uo2 = uo;
      } else if (p->cls == LANE_ENCODER) {
        /* pcmdsd takes the reference words with the graph words */
        s = draining ? lsx_pcmdsd_drain(&p->inner[f], co, &uo) :
            lsx_pcmdsd_flow_lane(&p->inner[f], ci, ri, co, &ui, &uo);
        s2 = s; ui2 = ui; uo2 = uo;
      } else if (p->cls == LANE_NATIVE) {
        /* rate pairs internally (literal-support selection per stage) */
        s = draining ? lsx_rate_drain_lane(&p->inner[f], ro, co, &uo) :
            lsx_rate_flow_lane(&p->inner[f], ri, ci, ro, co, &ui, &uo);
        s2 = s; ui2 = ui; uo2 = uo;
      } else if (p->cls == LANE_PASS) {
        s = call(&p->inner[f], draining ? NULL : ci, co, &ui, &uo);
        if (draining ? uo != 0 : uo != ui) {
          lsx_fail("%s: analysis effect changed its stream", effp->handler.name);
          return LSX_EFF_FATAL;
        }
        if (uo) memcpy(ro, ri, uo * sizeof(*ro));
        s2 = s; ui2 = ui; uo2 = uo;
      } else {
        s = call(&p->inner[f], draining ? NULL : ci, co, &ui, &uo);
        if (s == LSX_EFF_FATAL) return s;
        s2 = call(&p->shadow[f], draining ? NULL : ri, ro, &ui2, &uo2);
      }
      if (s == LSX_EFF_FATAL || s2 == LSX_EFF_FATAL) return LSX_EFF_FATAL;
      if (s2 != s || ui2 != ui || uo2 != uo || (f && (ui != first_used ||
          uo != first_made || s != st))) {
        lsx_fail("%s: reference lane flowed differently", effp->handler.name);
        return LSX_EFF_FATAL;
      }
      if (!f) {first_used = ui; first_made = uo; st = s;}
      if (p->cls == LANE_REACH || p->cls == LANE_SETTLE) {
        lane_dirty *d = &p->dirty[f];
        if (!draining) {
          if (!dirty_scan(d, ci, ri, ui)) return LSX_EFF_FATAL;
          d->nin += (int64_t)ui;
          if (!dirty_head_window(p, d)) return LSX_EFF_FATAL;
        } else if (!dirty_tail_window(p, d)) return LSX_EFF_FATAL;
        splice(p, f, co, ro, uo);
      }
    }
    used = first_used; made = first_made;
    inter(p->co, p->cap, made, och, ostride, 0, obuf);
    if (p->cls != LANE_ENCODER) inter(p->ro, p->cap, made, och, ostride, och, obuf);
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
  for (f = 0; f < p->flows; ++f) {
    p->inner[f].handler.stop(&p->inner[f]);
    if (p->shadow) p->shadow[f].handler.stop(&p->shadow[f]);
  }
  sum_clips(effp, p);
  return SOX_SUCCESS;
}

static int lane_kill(sox_effect_t *effp)
{
  lane_priv *p = effp->priv;
  size_t f;
  if (!p) return SOX_SUCCESS;
  if (p->inner) {
    p->inner[0].handler.kill(&p->inner[0]); /* once, as sox_delete_effect */
    for (f = 0; f < p->flows; ++f) free(p->inner[f].priv);
    free(p->inner);
  }
  if (p->shadow) {
    /* The shadow shares the options parsed before start (as extra flows
     * do); its per-flow state was released by stop. */
    for (f = 0; f < p->flows; ++f) free(p->shadow[f].priv);
    free(p->shadow);
  }
  if (p->dirty) {
    for (f = 0; f < p->flows; ++f) free(p->dirty[f].iv);
    free(p->dirty);
  }
  free(p->ci); free(p->ri); free(p->co); free(p->ro);
  return SOX_SUCCESS;
}

static int lane_start(sox_effect_t *effp UNUSED) {return SOX_SUCCESS;}

/* Reach of a block-arithmetic effect without internal pairing: its output
 * per input ratio, its FIR reach in input words (both directions) and any
 * edge-predictor window. No such effect is admitted yet. */
static int lane_reach(sox_effect_t const *e UNUSED, double *ratio UNUSED,
    double *reach UNUSED, double *window UNUSED)
{
  return 0;
}

/* Wrap effp if a lane is open on chain. Returns nonzero when handled, with
 * the sox_add_effect result in *result. */
int lsx_dsd_lane_wrap(sox_effects_chain_t *chain, sox_effect_t *effp,
    sox_signalinfo_t *in, sox_signalinfo_t const *out, int *result)
{
  sox_effect_t *proto, *inner = NULL, *shadow = NULL, *wrap;
  sox_signalinfo_t in0 = *in, in1;
  lane_priv *p;
  lane_class cls;
  size_t f;
  int ret;
  double settle = 0.;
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
  cls = classify(effp->handler.name, !lane_source);
  lane_source = 1;
  if (cls == LANE_SOURCE) {
    if (strcmp(effp->handler.name, "dsdpcm")) {
      lsx_fail("lane: the first lane effect must be dsdpcm, not %s", effp->handler.name);
      *result = SOX_EOF; return 1;
    }
    lsx_dsdpcm_enable_lane(effp);
  }
  if (cls == LANE_ENCODER) lsx_pcmdsd_enable_lane(effp);
  /* The shadow is a pristine copy of the options-parsed effect. */
  proto = lsx_malloc(sizeof(*proto));
  *proto = *effp;
  proto->priv = lsx_memdup(effp->priv, effp->handler.priv_size);
  ret = lsx_effect_instantiate(chain, effp, in, out, &inner);
  if (ret == SOX_EFF_NULL) {free(proto->priv); free(proto); *result = SOX_SUCCESS; return 1;}
  if (ret != SOX_SUCCESS) {free(proto->priv); free(proto); *result = ret; return 1;}
  if ((cls == LANE_REACH || cls == LANE_NATIVE) && inner[0].flows == 1) cls = LANE_UNSPLICED;
  if (cls == LANE_UNSPLICED && inner[0].flows > 1 && lsx_biquad_settle(&inner[0], &settle))
    cls = LANE_SETTLE;
  if (cls == LANE_EXACT || cls == LANE_REACH || cls == LANE_SETTLE || cls == LANE_UNSPLICED) {
    in1 = in0;
    if (in0.mult) in1.mult = NULL; /* the guard multiplier belongs to the inner effect */
    ret = lsx_effect_instantiate(chain, proto, &in1, out, &shadow);
    if (ret != SOX_SUCCESS || shadow[0].flows != inner[0].flows ||
        in1.channels != in->channels || in1.rate != in->rate) {
      lsx_fail("%s: reference lane instance did not start like the effect",
          effp->handler.name);
      if (ret == SOX_SUCCESS) sox_delete_effect(shadow);
      else if (ret == SOX_EFF_NULL) free(proto);
      sox_delete_effect(inner);
      *result = SOX_EOF; return 1;
    }
    free(proto); /* the flow array holds its own copy */
  } else {free(proto->priv); free(proto);}

  p = lsx_calloc(1, sizeof(*p));
  p->cls = cls;
  p->inner = inner; p->shadow = shadow;
  p->flows = inner[0].flows;
  p->ich = inner[0].in_signal.channels;
  p->och = inner[0].out_signal.channels;
  p->cap = sox_globals.bufsiz;
  p->ci = lsx_calloc(p->cap * (p->flows == 1 ? p->ich : p->flows), sizeof(sox_sample_t));
  p->ri = lsx_calloc(p->cap * (p->flows == 1 ? p->ich : p->flows), sizeof(sox_sample_t));
  p->co = lsx_calloc(p->cap * (p->flows == 1 ? p->och : p->flows), sizeof(sox_sample_t));
  p->ro = lsx_calloc(p->cap * (p->flows == 1 ? p->och : p->flows), sizeof(sox_sample_t));
  if (cls == LANE_REACH) {
    if (!lane_reach(&inner[0], &p->ratio, &p->reach, &p->window)) {
      lsx_fail("%s: reference lane reach unavailable", effp->handler.name);
      sox_delete_effect(inner);
      if (shadow) sox_delete_effect(shadow);
      free(p->ci); free(p->ri); free(p->co); free(p->ro); free(p);
      *result = SOX_EOF; return 1;
    }
    p->tail = p->reach;
    p->dirty = lsx_calloc(p->flows, sizeof(*p->dirty));
  }
  if (cls == LANE_SETTLE) {
    /* causal: an output reads the inputs up to its own time */
    p->ratio = 1.; p->reach = 0.; p->tail = settle; p->window = 0.;
    p->dirty = lsx_calloc(p->flows, sizeof(*p->dirty));
  }
  lsx_debug("DSD zero-spill lane: %s %s (flows=%lu ratio=%.9g reach=%.6g tail=%.6g window=%.6g rate=%.17g)",
      effp->handler.name, lane_class_name[cls], (unsigned long)p->flows,
      p->ratio, p->reach, p->tail, p->window, inner[0].in_signal.rate);

  wrap = lsx_calloc(1, sizeof(*wrap));
  *wrap = inner[0];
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
  for (f = 0; f < p->flows; ++f)
    if (inner[f].imin) wrap->imin = inner[f].imin * 2 * (p->flows == 1 ? 1 : p->flows);
  lsx_effects_chain_append(chain, wrap);
  /* After the encoder the stream is native DSD: no reference words. */
  if (cls == LANE_ENCODER) lsx_dsd_lane_close();
  *result = SOX_SUCCESS;
  return 1;
}
