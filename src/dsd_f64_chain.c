/* A chain of effects on binary64 samples (effects_f64.h, OI-PREC-01).
 *
 * The caller adds effects with sox_add_effect, exactly as for the integer
 * chain: the same options, start functions, signal negotiation, automatic
 * effects and random seeds. This file then moves binary64 frames through them.
 *
 * In a paired chain each frame carries N continued words and N reference words
 * (docs/dsd/ZERO_SPILL.md); dsd_lane.c describes the same classes for the
 * integer chain. vol, gain, trim, pad, fade, TPDF dither and the biquads treat
 * channels independently: one instance runs over 2N channels. A recursive
 * filter then takes the reference word wherever its response to a differing
 * input word has decayed by 2^-64. remix and channels run a second instance on
 * the reference words. rate pairs its own stages. Noise-shaped and automatic
 * dither are not paired (owner G3): they process the continued words, and the
 * reference words become a copy. */
#include "effects_f64.h"
#include "dsd.h"
#include <math.h>
#include <string.h>

typedef struct {
  int64_t (*iv)[2];          /* differing input words [a, b), ascending */
  size_t n, cap;
  int64_t nin, nout;
} dirty_words;

typedef struct {
  enum {STAGE_DOUBLE, STAGE_SHADOW, STAGE_RATE, STAGE_UNPAIRED} cls;
  lsx_f64_flow_fn flow;
  lsx_f64_drain_fn drain;    /* NULL: nothing to drain */
  sox_effect_t *inner, *shadow;
  size_t flows;
  unsigned ich, och;         /* N at the input and at the output */
  double behind;             /* settle length; 0: no splice */
  dirty_words *dirty;        /* per continued channel */
  int ended, done;           /* no more input; no more output */
  double *out;               /* cap frames */
  size_t beg, end;
} chain_stage;

struct lsx_f64_chain {
  int paired, encoded;
  double decoded_hz, encoded_hz;
  uint64_t history;          /* ledger bytes of the resamplers' histories */
  chain_stage *stage;
  size_t stages, room;
  sox_signalinfo_t signal;
  size_t cap;                /* frames per buffer */
  double *in;
  size_t in_beg, in_end;
  int in_eof, failed;
  double *work[3];           /* planar or picked input, output, shadow output */
  double *result;            /* output frames, normalized, without references */
};

static sox_effects_chain_t *open_on;
static lsx_f64_chain *open_chain;

static const struct effect_form {
  const char *name;
  lsx_f64_flow_fn flow;
  lsx_f64_drain_fn drain;
  int pairs;
} forms[] = {
  {"vol", lsx_vol_flow_f64, NULL, 0}, {"gain", lsx_gain_flow_f64, NULL, 0},
  {"trim", lsx_trim_flow_f64, lsx_trim_drain_f64, 0},
  {"pad", lsx_pad_flow_f64, lsx_pad_drain_f64, 0},
  {"fade", lsx_fade_flow_f64, lsx_fade_drain_f64, 0},
  {"remix", lsx_remix_flow_f64, NULL, 0}, {"channels", lsx_remix_flow_f64, NULL, 0},
  {"dither", lsx_dither_flow_f64, NULL, 0}, {"rate", NULL, NULL, 1},
  {"allpass", lsx_biquad_flow_f64, NULL, 1}, {"band", lsx_biquad_flow_f64, NULL, 1},
  {"bandpass", lsx_biquad_flow_f64, NULL, 1}, {"bandreject", lsx_biquad_flow_f64, NULL, 1},
  {"bass", lsx_biquad_flow_f64, NULL, 1}, {"biquad", lsx_biquad_flow_f64, NULL, 1},
  {"deemph", lsx_biquad_flow_f64, NULL, 1}, {"equalizer", lsx_biquad_flow_f64, NULL, 1},
  {"highpass", lsx_biquad_flow_f64, NULL, 1}, {"lowpass", lsx_biquad_flow_f64, NULL, 1},
  {"riaa", lsx_biquad_flow_f64, NULL, 1}, {"treble", lsx_biquad_flow_f64, NULL, 1}
};

static const struct effect_form *form_of(const char *name)
{
  size_t i;
  for (i = 0; name && i < array_length(forms); ++i)
    if (!strcmp(name, forms[i].name)) return &forms[i];
  return NULL;
}

int lsx_f64_effect_supported(const char *name) {return form_of(name) != NULL;}

int lsx_f64_effect_pairs(const char *name)
{
  const struct effect_form *f = form_of(name);
  return f && f->pairs;
}

lsx_f64_chain *lsx_f64_chain_create(int paired, double decoded_hz, double encoded_hz)
{
  lsx_f64_chain *c = lsx_dsd_calloc(1, sizeof(*c));
  if (c) {c->paired = paired; c->decoded_hz = decoded_hz; c->encoded_hz = encoded_hz;}
  return c;
}

void lsx_f64_chain_open(lsx_f64_chain *c, sox_effects_chain_t *chain)
{
  open_chain = c; open_on = chain;
}

void lsx_f64_chain_close(void) {open_chain = NULL; open_on = NULL;}

/* An entry in the SoX chain for its report: a name and the signals. */
static void note(sox_effects_chain_t *chain, const char *name, unsigned flags,
    const sox_signalinfo_t *in, const sox_signalinfo_t *out)
{
  const sox_effect_handler_t handler = {name, NULL, flags, NULL, NULL, NULL, NULL,
      NULL, NULL, 0, NULL, NULL, NULL};
  sox_effect_t *e = sox_create_effect(&handler);
  e->global_info = &chain->global_info;
  e->in_signal = *in;
  e->out_signal = *out;
  e->flows = 1;
  lsx_effects_chain_append(chain, e);
}

/* The input, the decoder, the encoder, DoP and the output are not effects
 * here. They only set the signal, as their effects do. */
static int marker(sox_effects_chain_t *chain, sox_effect_t *effp, sox_signalinfo_t *in)
{
  const sox_signalinfo_t before = *in;
  const char *name = effp->handler.name;
  if (!strcmp(name, "dsdpcm")) {
    in->rate = open_chain->decoded_hz;
    in->precision = SOX_SAMPLE_PRECISION;
    if (in->length != SOX_UNKNOWN_LEN)
      in->length = before.length / before.rate * in->rate + .5;
  } else if (!strcmp(name, "pcmdsd")) {
    open_chain->signal = before;
    open_chain->encoded = 1;
    in->rate = open_chain->encoded_hz;
    in->precision = 1;
  } else if (!strcmp(name, "dop")) {
    in->rate = before.rate / 16;
    in->precision = 24;
  } else if (!strcmp(name, "output") && !open_chain->encoded) open_chain->signal = before;
  note(chain, name, effp->handler.flags, &before, in);
  effp->handler.kill(effp); /* its options; it never started */
  free(effp->priv);
  effp->priv = NULL;
  return SOX_SUCCESS;
}

static chain_stage *new_stage(lsx_f64_chain *c)
{
  if (c->stages == c->room) {
    chain_stage *s = lsx_dsd_realloc(c->stage, (c->room + 8) * sizeof(*s));
    if (!s) return NULL;
    c->stage = s;
    c->room += 8;
  }
  memset(&c->stage[c->stages], 0, sizeof(c->stage[0]));
  return &c->stage[c->stages];
}

/* Called for every effect that is added while a chain is open. */
int lsx_f64_chain_wrap(sox_effects_chain_t *chain, sox_effect_t *effp,
    sox_signalinfo_t *in, sox_signalinfo_t const *out, int *result)
{
  static const char *const markers[] = {"input", "dsdpcm", "pcmdsd", "dop", "output"};
  lsx_f64_chain *c = open_chain;
  const struct effect_form *form;
  sox_effect_t *proto = NULL;
  sox_signalinfo_t in0 = *in, wide;
  const sox_int32_t seed = sox_globals.ranqd1;
  chain_stage *s;
  size_t i;
  int ret;
  if (!c || chain != open_on) return 0;
  for (i = 0; i < array_length(markers); ++i)
    if (!strcmp(effp->handler.name, markers[i])) {
      *result = marker(chain, effp, in);
      return 1;
    }
  *result = SOX_EOF;
  if (!(form = form_of(effp->handler.name))) {
    lsx_fail("%s: no binary64 form of this effect", effp->handler.name);
    return 1;
  }
  if (!(s = new_stage(c))) return 1;
  s->flow = form->flow;
  s->drain = form->drain;
  s->ich = in0.channels;
  if (!strcmp(form->name, "rate")) {s->cls = STAGE_RATE; lsx_rate_enable_f64(effp);}
  else if (!strcmp(form->name, "remix") || !strcmp(form->name, "channels")) s->cls = STAGE_SHADOW;
  else if (!strcmp(form->name, "dither") && !lsx_dither_lane_local(effp)) s->cls = STAGE_UNPAIRED;
  else s->cls = STAGE_DOUBLE;
  if (c->paired && s->cls == STAGE_SHADOW) {
    proto = lsx_malloc(sizeof(*proto));
    *proto = *effp;
    proto->priv = lsx_memdup(effp->priv, effp->handler.priv_size);
  }
  if (c->paired && s->cls == STAGE_DOUBLE) {
    if (!strcmp(form->name, "vol")) lsx_vol_enable_lane(effp, in0.channels);
    if (!strcmp(form->name, "dither")) lsx_dither_enable_lane(effp, in0.channels);
    wide = in0;
    wide.channels *= 2;
    if (wide.length != SOX_UNKNOWN_LEN && wide.length != SOX_UNSPEC) wide.length *= 2;
    ret = lsx_effect_instantiate(chain, effp, &wide, out, &s->inner);
    if (ret == SOX_SUCCESS) {
      *in = wide;
      in->channels /= 2;
      if (in->length != SOX_UNKNOWN_LEN && in->length != SOX_UNSPEC) in->length /= 2;
    }
  } else ret = lsx_effect_instantiate(chain, effp, in, out, &s->inner);
  if (ret != SOX_SUCCESS) {
    if (proto) {free(proto->priv); free(proto);}
    *result = ret == SOX_EFF_NULL ? SOX_SUCCESS : ret;
    return 1;
  }
  ++c->stages; /* destroy releases the instance from here on */
  s->flows = s->inner[0].flows;
  s->och = in->channels;
  if (s->cls == STAGE_RATE) {
    const size_t bytes = lsx_rate_f64_history(&s->inner[0]);
    if (!lsx_dsd_memory_claim(bytes)) return 1;
    c->history += bytes;
  }
  if (proto) {
    sox_signalinfo_t again = in0;
    const sox_int32_t after = sox_globals.ranqd1;
    again.mult = NULL;
    sox_globals.ranqd1 = seed;
    ret = lsx_effect_instantiate(chain, proto, &again, out, &s->shadow);
    sox_globals.ranqd1 = after;
    if (ret != SOX_SUCCESS) {
      lsx_fail("%s: reference instance did not start like the effect", form->name);
      if (ret == SOX_EFF_NULL) free(proto);
      return 1;
    }
    free(proto);
  }
  if (c->paired && s->cls == STAGE_DOUBLE && lsx_biquad_settle(&s->inner[0], &s->behind)) {
    s->dirty = lsx_dsd_calloc(s->ich, sizeof(*s->dirty));
    if (!s->dirty) return 1;
  } else s->behind = 0;
  if (c->paired && s->cls == STAGE_UNPAIRED)
    lsx_report("DSD zero-spill: %s is not paired; after it the output may differ from "
        "the pre-edge-fix result outside the edge zone", form->name);
  lsx_debug("binary64 effect: %s (%lu flows%s)", form->name, (unsigned long)s->flows,
      c->paired ? ", paired" : "");
  note(chain, form->name, s->inner[0].handler.flags, &in0, in);
  *result = SOX_SUCCESS;
  return 1;
}

int lsx_f64_chain_ends_with_rate(const lsx_f64_chain *c)
{
  return c->stages && c->stage[c->stages - 1].cls == STAGE_RATE;
}
const sox_signalinfo_t *lsx_f64_chain_signal(const lsx_f64_chain *c) {return &c->signal;}

int lsx_f64_chain_start(lsx_f64_chain *c, size_t *max_in)
{
  const unsigned lanes = c->paired ? 2 : 1;
  size_t i, widest = c->signal.channels;
  for (i = 0; i < c->stages; ++i)
    widest = max(widest, max(c->stage[i].ich, c->stage[i].och));
  /* rate has admitted stages for bufsiz / flows words per call */
  c->cap = min((size_t)4096, max((size_t)1, sox_globals.bufsiz / widest));
  c->in = lsx_dsd_malloc(c->cap * lanes * widest * sizeof(double));
  c->result = lsx_dsd_malloc(c->cap * lanes * widest * sizeof(double));
  if (!c->in || !c->result) return 0;
  for (i = 0; i < array_length(c->work); ++i)
    if (!(c->work[i] = lsx_dsd_malloc(c->cap * lanes * widest * sizeof(double)))) return 0;
  for (i = 0; i < c->stages; ++i)
    if (!(c->stage[i].out = lsx_dsd_malloc(c->cap * lanes * c->stage[i].och * sizeof(double))))
      return 0;
  *max_in = c->cap;
  return 1;
}

/* ---- zero-spill splice of a recursive filter ---- */

static int differs(dirty_words *d, const double *c, const double *r, size_t stride, size_t n)
{
  size_t i;
  for (i = 0; i < n; ++i) {
    const int64_t at = d->nin + (int64_t)i;
    if (!memcmp(c + i * stride, r + i * stride, sizeof(*c))) continue;
    if (d->n && d->iv[d->n - 1][1] == at) {++d->iv[d->n - 1][1]; continue;}
    if (d->n == d->cap) {
      const size_t cap = d->cap ? 2 * d->cap : 16;
      void *p = lsx_dsd_realloc(d->iv, cap * sizeof(*d->iv));
      if (!p) return 0;
      d->iv = p; d->cap = cap;
    }
    d->iv[d->n][0] = at; d->iv[d->n++][1] = at + 1;
  }
  d->nin += (int64_t)n;
  return 1;
}

static void splice(const chain_stage *s, dirty_words *d, double *c, const double *r,
    size_t stride, size_t n)
{
  size_t i, k = d->n;
  for (i = 0; i < n; ++i) {
    const int64_t at = d->nout + (int64_t)i;
    int near = 0;
    for (k = d->n; k && !near; --k) {
      if ((double)(d->iv[k - 1][1] - 1) + s->behind < (double)at) break;
      near = d->iv[k - 1][0] <= at;
    }
    if (!near) c[i * stride] = r[i * stride];
  }
  d->nout += (int64_t)n;
}

/* ---- one step of one stage ---- */

static int call(const chain_stage *s, sox_effect_t *e, const double *in, double *out,
    size_t *ni, size_t *no)
{
  if (in) return s->flow(e, in, out, ni, no);
  *ni = 0;
  if (s->drain) return s->drain(e, out, no);
  *no = 0;
  return SOX_EOF;
}

/* n frames at in (NULL: drain) to at most c->cap frames at s->out. */
static int step(lsx_f64_chain *c, chain_stage *s, const double *in, size_t n,
    size_t *used, size_t *made)
{
  const unsigned lanes = c->paired ? 2 : 1, iw = lanes * s->ich, ow = lanes * s->och;
  const size_t cap = c->cap;
  double *a = c->work[0], *b = c->work[1], *d = c->work[2];
  size_t i, f, ni, no;
  int status = SOX_SUCCESS;
  *used = *made = 0;
  if (s->flows == 1 && s->cls != STAGE_RATE) {
    /* one instance on interleaved channels */
    const int split = c->paired && s->cls != STAGE_DOUBLE;
    const unsigned iwide = split ? s->ich : iw, owide = split ? s->och : ow;
    unsigned lane;
    for (lane = 0; lane < (split && s->cls == STAGE_SHADOW ? 2u : 1u); ++lane) {
      const double *from = in;
      double *to = split ? b : s->out;
      int st;
      if (split && in) {
        for (i = 0; i < n; ++i) memcpy(a + i * iwide, in + i * iw + lane * iwide, iwide * sizeof(*a));
        from = a;
      }
      ni = n * iwide; no = cap * owide;
      st = call(s, lane ? &s->shadow[0] : &s->inner[0], from, to, &ni, &no);
      if (st == LSX_EFF_FATAL) return st;
      if (ni % iwide || no % owide || (lane && (ni / iwide != *used || no / owide != *made || st != status)))
        return LSX_EFF_FATAL;
      *used = ni / iwide; *made = no / owide; status = st;
      if (split) for (i = 0; i < *made; ++i) {
        memcpy(s->out + i * ow + lane * owide, b + i * owide, owide * sizeof(*b));
        if (s->cls == STAGE_UNPAIRED) memcpy(s->out + i * ow + owide, b + i * owide, owide * sizeof(*b));
      }
    }
    return status;
  }
  /* one flow per channel */
  if (s->flows != (s->cls == STAGE_DOUBLE ? iw : s->ich) || s->ich != s->och) return LSX_EFF_FATAL;
  if (in) for (f = 0; f < iw; ++f) for (i = 0; i < n; ++i) a[f * cap + i] = in[i * iw + f];
  for (f = 0; f < s->flows; ++f) {
    const double *from = in ? a + f * cap : NULL;
    double *to = b + f * cap, *ref = c->paired ? d + f * cap : NULL;
    int st;
    ni = in ? n : 0; no = cap;
    if (s->cls == STAGE_RATE)
      st = in ? lsx_rate_flow_f64(&s->inner[f], c->paired ? a + (s->ich + f) * cap : NULL,
              from, ref, to, &ni, &no) :
          lsx_rate_drain_f64(&s->inner[f], ref, to, &no);
    else st = call(s, &s->inner[f], from, to, &ni, &no);
    if (st == LSX_EFF_FATAL) return st;
    if (f && (ni != *used || no != *made || st != status)) return LSX_EFF_FATAL;
    *used = ni; *made = no; status = st;
  }
  for (f = 0; f < s->flows; ++f) {
    const unsigned at = (unsigned)f;
    for (i = 0; i < *made; ++i) s->out[i * ow + at] = b[f * cap + i];
    if (c->paired && s->cls != STAGE_DOUBLE) {
      const double *ref = s->cls == STAGE_RATE ? d + f * cap : b + f * cap;
      for (i = 0; i < *made; ++i) s->out[i * ow + s->och + at] = ref[i];
    }
  }
  if (s->dirty) for (f = 0; f < s->ich; ++f) {
    if (in && !differs(&s->dirty[f], in + f, in + s->ich + f, iw, *used)) return LSX_EFF_FATAL;
    splice(s, &s->dirty[f], s->out + f, s->out + s->och + f, ow, *made);
  }
  return status;
}

/* ---- the chain ---- */

int lsx_f64_chain_push(lsx_f64_chain *c, const double *cont, const double *ref, size_t frames)
{
  const unsigned n = c->stages ? c->stage[0].ich : c->signal.channels, w = c->paired ? 2 * n : n;
  const double unit = 2147483648.; /* exact: no sample is near the largest double */
  size_t i;
  unsigned k;
  if (c->failed || c->in_eof || c->in_beg != c->in_end || frames > c->cap || (c->paired && !ref))
    return 0;
  for (i = 0; i < frames; ++i) for (k = 0; k < n; ++k) {
    c->in[i * w + k] = cont[i * n + k] * unit;
    if (c->paired) c->in[i * w + n + k] = ref[i * n + k] * unit;
  }
  c->in_beg = 0; c->in_end = frames;
  return pcm_f64_all_finite(c->in, frames * w);
}

void lsx_f64_chain_eof(lsx_f64_chain *c) {c->in_eof = 1;}

static lsx_f64_chain_status result(lsx_f64_chain *c, double *from, size_t frames,
    const double **out, size_t *n)
{
  const unsigned ch = c->signal.channels, w = c->paired ? 2 * ch : ch;
  size_t i;
  for (i = 0; i < frames * w; ++i) c->result[i] = from[i] * 0x1p-31;
  if (!pcm_f64_all_finite(c->result, frames * w)) {
    lsx_fail("binary64 effects: a sample is not finite");
    c->failed = 1;
    return LSX_F64_CHAIN_FAILED;
  }
  *out = c->result; *n = frames;
  return LSX_F64_CHAIN_OUTPUT;
}

lsx_f64_chain_status lsx_f64_chain_pull(lsx_f64_chain *c, const double **out, size_t *n)
{
  unsigned idle = 0;
  *out = NULL; *n = 0;
  if (c->failed) return LSX_F64_CHAIN_FAILED;
  if (!c->stages) {
    const unsigned w = (c->paired ? 2 : 1) * c->signal.channels;
    if (c->in_beg < c->in_end) {
      lsx_f64_chain_status st = result(c, c->in + c->in_beg * w, c->in_end - c->in_beg, out, n);
      c->in_beg = c->in_end = 0;
      return st;
    }
    return c->in_eof ? LSX_F64_CHAIN_DONE : LSX_F64_CHAIN_NEED_INPUT;
  }
  for (;;) {
    chain_stage *last = &c->stage[c->stages - 1];
    size_t k;
    int moved = 0;
    if (last->beg < last->end) {
      const unsigned w = (c->paired ? 2 : 1) * last->och;
      lsx_f64_chain_status st = result(c, last->out + last->beg * w, last->end - last->beg, out, n);
      last->beg = last->end = 0;
      return st;
    }
    if (last->done) return LSX_F64_CHAIN_DONE;
    for (k = c->stages; k-- && !moved;) {
      chain_stage *s = &c->stage[k], *up = k ? &c->stage[k - 1] : NULL;
      size_t *beg = up ? &up->beg : &c->in_beg, *end = up ? &up->end : &c->in_end, used, made;
      const size_t w = (c->paired ? 2 : 1) * (size_t)s->ich;
      const int source_done = up ? up->done : c->in_eof;
      int st;
      if (s->done || s->beg < s->end) continue;
      if (!s->ended && *beg < *end) {
        st = step(c, s, (up ? up->out : c->in) + *beg * w, *end - *beg, &used, &made);
        if (st == LSX_EFF_FATAL) goto fatal;
        *beg += used;
        if (*beg == *end) *beg = *end = 0;
        if (st != SOX_SUCCESS) {
          /* This effect takes no more input: what comes before it stops. */
          size_t j;
          s->ended = 1;
          for (j = 0; j < k; ++j) {c->stage[j].done = 1; c->stage[j].beg = c->stage[j].end = 0;}
          c->in_eof = 1; c->in_beg = c->in_end = 0;
        }
        idle = used || made || st != SOX_SUCCESS ? 0 : idle + 1;
        if (idle > 1) goto fatal;
      } else if (s->ended || source_done) {
        st = step(c, s, NULL, 0, &used, &made);
        if (st == LSX_EFF_FATAL) goto fatal;
        if (!made || st != SOX_SUCCESS) s->done = 1;
      } else continue;
      s->beg = 0; s->end = made;
      moved = 1;
    }
    if (!moved) return LSX_F64_CHAIN_NEED_INPUT;
  }
fatal:
  lsx_fail("binary64 effects: an effect failed");
  c->failed = 1;
  return LSX_F64_CHAIN_FAILED;
}

void lsx_f64_chain_destroy(lsx_f64_chain *c)
{
  size_t i, f;
  if (!c) return;
  for (i = 0; i < c->stages; ++i) {
    chain_stage *s = &c->stage[i];
    if (s->shadow) {
      /* It shares the options of the inner instance, which is killed below. */
      for (f = 0; f < s->shadow[0].flows; ++f) {
        s->shadow[f].handler.stop(&s->shadow[f]);
        if (!strcmp(s->shadow[f].handler.name, "channels")) /* makes its own map */
          s->shadow[f].handler.kill(&s->shadow[f]);
        free(s->shadow[f].priv);
      }
      free(s->shadow);
    }
    if (s->inner) {
      if (c->paired && s->cls == STAGE_DOUBLE)
        for (f = s->ich; f < s->flows; ++f) s->inner[f].clips = 0; /* reference flows */
      sox_delete_effect(s->inner);
    }
    if (s->dirty) for (f = 0; f < s->ich; ++f) lsx_dsd_free(s->dirty[f].iv);
    lsx_dsd_free(s->dirty);
    lsx_dsd_free(s->out);
  }
  lsx_dsd_memory_release(c->history);
  lsx_dsd_free(c->stage);
  lsx_dsd_free(c->in);
  lsx_dsd_free(c->result);
  for (i = 0; i < array_length(c->work); ++i) lsx_dsd_free(c->work[i]);
  lsx_dsd_free(c);
}
