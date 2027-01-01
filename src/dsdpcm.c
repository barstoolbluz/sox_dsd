/* P07 explicit DSD to PCM graph boundary.  This wrapper is per-channel:
 * effects.c copies the parsed option prefix, then each clone owns its decoder.
 * The binary64 result is intentionally saturated at SoX's int32 boundary. */
#include "sox_i.h"
#include "dsd.h"
#include "dsd_stats.h"
#include "dsd_decode.h"
#include "fifo.h"
#include "dsd_f64_decode.h"
#include "dsd_fir_batch.h"
#include "dsd_team.h"
#include <inttypes.h>
#include <math.h>
#include <string.h>

#define DSDPCM_BATCH 256

/* Each decoder flow owns a checked FIFO. Only the immediately adjacent
 * encoder flow reads it; the effects scheduler completes each stage's
 * parallel team before invoking the next stage. Preserve int32 graph
 * semantics and check the continued word at consumption. */
struct lsx_dsdpcm_reference {
  sox_dsd_decoder_t *decoder;
  fifo_t fifo;
  double pcm[DSDPCM_BATCH];
};
void lsx_dsdpcm_enable_reference(sox_effect_t *e)
{((lsx_dsdpcm_private *)e->priv)->paired_reference=1;}
void lsx_dsdpcm_enable_lane(sox_effect_t *e)
{((lsx_dsdpcm_private *)e->priv)->lane=1;}
const lsx_dsd_int32_pair *lsx_dsdpcm_reference_peek(sox_effect_t *e,size_t n)
{
  lsx_dsdpcm_private *p=e->priv;
  if (!p->edge_reference || n>lsx_fifo_occupancy(&p->edge_reference->fifo)) return NULL;
  return lsx_fifo_read_ptr(&p->edge_reference->fifo);
}
int lsx_dsdpcm_reference_consume(sox_effect_t *e,size_t n)
{
  lsx_dsdpcm_private *p=e->priv;
  if (!p->edge_reference || n>lsx_fifo_occupancy(&p->edge_reference->fifo)) return 0;
  if (n) lsx_fifo_read(&p->edge_reference->fifo,n,NULL);
  return 1;
}
int lsx_dsdpcm_reference_empty(sox_effect_t *e)
{
  lsx_dsdpcm_private *p=e->priv;
  return p->edge_reference && !lsx_fifo_occupancy(&p->edge_reference->fifo);
}
static void reference_destroy(lsx_dsdpcm_private *p)
{
  struct lsx_dsdpcm_reference *r=p->edge_reference;
  if (!r) return;
  lsx_dsd_memory_release(r->fifo.allocation);
  lsx_fifo_delete(&r->fifo);
  sox_dsd_decoder_destroy(r->decoder);lsx_dsd_free(r);p->edge_reference=NULL;
}
static int reference_append(lsx_dsdpcm_private *p,const sox_sample_t *continued,size_t n)
{
  struct lsx_dsdpcm_reference *r=p->edge_reference;
  void *buf;sox_sample_t dummy_clips=0;SOX_SAMPLE_LOCALS;
  if (!n) return 1;
  if (!lsx_fifo_reserve_checked(&r->fifo,n,&buf)) return 0;
  lsx_dsd_int32_pair *out=buf;
  for (size_t i=0;i<n;++i) {
    if (!isfinite(r->pcm[i])) return 0;
    out[i].reference=SOX_FLOAT_64BIT_TO_SAMPLE(r->pcm[i],dummy_clips);
    out[i].continued=continued[i];
  }
  return 1;
}
int lsx_dsdpcm_start(sox_effect_t *effect)
{
  lsx_dsdpcm_private *priv=effect->priv;
  sox_dsd_decode_options_t opts;
  const lsx_dsd_frontend_profile *profile;
  uint32_t input_hz, output_hz;
  sox_dsd_status_t rc;
  if (!lsx_dsd_integer_rate(effect->in_signal.rate, &input_hz)) {
    lsx_fail("dsdpcm: native input sample rate must be integer Hz");
    return SOX_EOF;
  }
  if (priv->options.pinned_native_hz && priv->options.pinned_native_hz!=input_hz) {
    lsx_fail("dsdpcm: versioned decoder ID is for a different native DSD clock");
    return SOX_EOF;
  }
  profile=lsx_dsd_frontend_profile_find(input_hz,priv->options.profile);
  if (!profile) {
    lsx_fail("dsdpcm: unsupported reconstruction rate/profile");
    return SOX_EOF;
  }
  output_hz=priv->options.rate_hz ? priv->options.rate_hz : profile->intermediate_hz;
  sox_dsd_decode_options_init(&opts);
  opts.native_hz=input_hz;
  opts.output_hz=output_hz;
  opts.channels=1;
  opts.profile=(sox_dsd_decode_profile_t)priv->options.profile;
  opts.level=(sox_dsd_decode_level_t)priv->options.level;
  opts.bandwidth=(sox_dsd_decode_bandwidth_t)priv->options.bandwidth;
  /* A paired decoder runs its numeric-zero reference reconstruction only
   * near the edges; the transcode reference and the lane both use it. */
  rc=priv->lane || priv->paired_reference ?
      lsx_dsd_decoder_create_paired(&opts,&priv->decoder) :
      sox_dsd_decoder_create(&opts,&priv->decoder);
  if (rc!=SOX_DSD_OK) {
    lsx_fail("dsdpcm: cannot initialize %.0f Hz -> %u Hz reconstruction: %d",
        effect->in_signal.rate,output_hz,(int)rc);
    return SOX_EOF;
  }
  if (priv->paired_reference) {
    priv->edge_reference=lsx_dsd_calloc(1,sizeof(*priv->edge_reference));
    if (!priv->edge_reference) {
      reference_destroy(priv);sox_dsd_decoder_destroy(priv->decoder);priv->decoder=NULL;
      lsx_fail("dsdpcm: reference decoder initialization failed");return SOX_EOF;
    }
    lsx_fifo_create(&priv->edge_reference->fifo,sizeof(lsx_dsd_int32_pair));
  }
  effect->out_signal.rate=output_hz;
  effect->out_signal.precision=SOX_SAMPLE_PRECISION;
  priv->graph_clips=0;
  priv->max_preclip=0;
  return SOX_SUCCESS;
}

/* An entire effect block must fail before graph interleaving on clip-error. */
static int pcm_convert(sox_effect_t *effect,const double *in,
    sox_sample_t *out,size_t count)
{
  lsx_dsdpcm_private *priv=effect->priv;
  size_t i;
  SOX_SAMPLE_LOCALS;
  for (i=0;i<count;i++) {
    double magnitude=fabs(in[i]);
    if (!isfinite(magnitude)) {
      lsx_fail("dsdpcm: nonfinite reconstructed sample (channel %lu)",
          (unsigned long)effect->flow);
      return LSX_EFF_FATAL;
    }
    if (magnitude>priv->max_preclip) priv->max_preclip=magnitude;
    if (in[i] >= 1. || in[i] < -1.) {
      ++priv->graph_clips;
      if (priv->options.clip==LSX_DSD_CLIP_ERROR) {
        lsx_fail("dsdpcm: --dsd-clip error: channel %lu, sample magnitude %.9g",
            (unsigned long)effect->flow,magnitude);
        return LSX_EFF_FATAL;
      }
    }
    out[i]=SOX_FLOAT_64BIT_TO_SAMPLE(in[i],effect->clips);
  }
  return SOX_SUCCESS;
}

int lsx_dsdpcm_flow(sox_effect_t *effect,const sox_sample_t *input,
    sox_sample_t *output,size_t *in_count,size_t *out_count)
{
  lsx_dsdpcm_private *priv=effect->priv;
  double temp[DSDPCM_BATCH];
  size_t in_cap=*in_count, out_cap=*out_count;
  size_t produced=out_cap<DSDPCM_BATCH?out_cap:DSDPCM_BATCH;
  sox_dsd_status_t rc;
  *in_count=*out_count=0;
  if (!produced) return SOX_SUCCESS;
  rc=priv->edge_reference ?
      lsx_dsd_decoder_process_ref(priv->decoder,input,&in_cap,temp,
          priv->edge_reference->pcm,&produced) :
      sox_dsd_decoder_process(priv->decoder,input,&in_cap,temp,&produced);
  if (rc!=SOX_DSD_NEED_OUTPUT && rc!=SOX_DSD_NEED_INPUT) {
    lsx_fail("dsdpcm: binary64 stream failed (%d)",(int)rc);
    return LSX_EFF_FATAL;
  }
  if (pcm_convert(effect,temp,output,produced)==LSX_EFF_FATAL)
    return LSX_EFF_FATAL;
  if (priv->edge_reference && !reference_append(priv,output,produced)) {
    lsx_fail("dsdpcm: paired reference flow failed");return LSX_EFF_FATAL;
  }
  *in_count=in_cap;
  *out_count=produced;
  return SOX_SUCCESS;
}

int lsx_dsdpcm_drain(sox_effect_t *effect,sox_sample_t *output,size_t *out_count)
{
  lsx_dsdpcm_private *priv=effect->priv;
  double temp[DSDPCM_BATCH];
  size_t n=*out_count<DSDPCM_BATCH?*out_count:DSDPCM_BATCH;
  sox_dsd_status_t rc;
  *out_count=0;
  if (!n) return SOX_EOF;
  rc=priv->edge_reference ?
      lsx_dsd_decoder_finish_ref(priv->decoder,temp,priv->edge_reference->pcm,&n) :
      sox_dsd_decoder_finish(priv->decoder,temp,&n);
  if (rc!=SOX_DSD_NEED_OUTPUT && rc!=SOX_DSD_DONE) {
    lsx_fail("dsdpcm: binary64 finalization failed (%d)",(int)rc);
    return LSX_EFF_FATAL;
  }
  if (pcm_convert(effect,temp,output,n)==LSX_EFF_FATAL)
    return LSX_EFF_FATAL;
  if (priv->edge_reference && !reference_append(priv,output,n)) {
    lsx_fail("dsdpcm: paired reference drain failed");return LSX_EFF_FATAL;
  }
  *out_count=n;
  return rc==SOX_DSD_DONE ? SOX_EOF : SOX_SUCCESS;
}

/* Lane source: the continued words through the graph conversion (clip
 * accounting, policy), the reference words through the same saturating
 * conversion without accounting. */
static void reference_convert(const double *in,sox_sample_t *out,size_t n)
{
  sox_sample_t dummy_clips=0;
  size_t i;
  SOX_SAMPLE_LOCALS;
  for (i=0;i<n;i++) out[i]=SOX_FLOAT_64BIT_TO_SAMPLE(in[i],dummy_clips);
  (void)dummy_clips;
}

int lsx_dsdpcm_flow_lane(sox_effect_t *effect,const sox_sample_t *input,
    sox_sample_t *output,sox_sample_t *output_ref,size_t *in_count,size_t *out_count)
{
  lsx_dsdpcm_private *priv=effect->priv;
  double temp[DSDPCM_BATCH],temp_ref[DSDPCM_BATCH];
  size_t in_cap=*in_count, out_cap=*out_count;
  size_t produced=out_cap<DSDPCM_BATCH?out_cap:DSDPCM_BATCH;
  sox_dsd_status_t rc;
  *in_count=*out_count=0;
  if (!priv->lane || priv->edge_reference) {
    lsx_fail("dsdpcm: lane flow without a paired decoder");return LSX_EFF_FATAL;
  }
  if (!produced) return SOX_SUCCESS;
  rc=lsx_dsd_decoder_process_ref(priv->decoder,input,&in_cap,temp,temp_ref,&produced);
  if (rc!=SOX_DSD_NEED_OUTPUT && rc!=SOX_DSD_NEED_INPUT) {
    lsx_fail("dsdpcm: binary64 stream failed (%d)",(int)rc);
    return LSX_EFF_FATAL;
  }
  if (pcm_convert(effect,temp,output,produced)==LSX_EFF_FATAL)
    return LSX_EFF_FATAL;
  reference_convert(temp_ref,output_ref,produced);
  *in_count=in_cap;
  *out_count=produced;
  return SOX_SUCCESS;
}

int lsx_dsdpcm_drain_lane(sox_effect_t *effect,sox_sample_t *output,
    sox_sample_t *output_ref,size_t *out_count)
{
  lsx_dsdpcm_private *priv=effect->priv;
  double temp[DSDPCM_BATCH],temp_ref[DSDPCM_BATCH];
  size_t n=*out_count<DSDPCM_BATCH?*out_count:DSDPCM_BATCH;
  sox_dsd_status_t rc;
  *out_count=0;
  if (!priv->lane) {lsx_fail("dsdpcm: lane drain without a paired decoder");return LSX_EFF_FATAL;}
  if (!n) return SOX_EOF;
  rc=lsx_dsd_decoder_finish_ref(priv->decoder,temp,temp_ref,&n);
  if (rc!=SOX_DSD_NEED_OUTPUT && rc!=SOX_DSD_DONE) {
    lsx_fail("dsdpcm: binary64 finalization failed (%d)",(int)rc);
    return LSX_EFF_FATAL;
  }
  if (pcm_convert(effect,temp,output,n)==LSX_EFF_FATAL)
    return LSX_EFF_FATAL;
  reference_convert(temp_ref,output_ref,n);
  *out_count=n;
  return rc==SOX_DSD_DONE ? SOX_EOF : SOX_SUCCESS;
}

struct lsx_dsdpcm_engine {
  lsx_dsd_f64_decode decoder;
  sox_effect_t *flows;
  unsigned channels;
  size_t frames;                       /* of the two buffers */
  size_t have;                         /* frames in them */
  uint64_t taken;                      /* frames that the graph has */
  double *pcm,*ref;
  int failed,done;
};

static int engine_allowed;
void lsx_dsdpcm_engine_allow(int allow) {engine_allowed=allow;}
lsx_dsdpcm_engine *lsx_dsdpcm_engine_create(sox_effect_t *flows,unsigned channels,size_t frames)
{
  sox_dsd_decoder_t *lane[LSX_DSD_RECONSTRUCTION_MAX_CHANNELS];
  sox_dsd_decode_options_t opts;
  lsx_dsdpcm_engine *e;
  uint32_t hz;
  unsigned c;
  const size_t bytes=frames*channels*sizeof(double);
  if (!engine_allowed || !channels || channels>LSX_DSD_RECONSTRUCTION_MAX_CHANNELS ||
      !lsx_dsd_integer_rate(flows->in_signal.rate,&hz)) return NULL;
  for (c=0;c<channels;++c) {
    const lsx_dsdpcm_private *p=flows[c].priv;
    if (!p->lane || p->edge_reference || !(lane[c]=p->decoder)) return NULL;
  }
  {
    const lsx_dsdpcm_private *p=flows->priv;
    sox_dsd_decode_options_init(&opts);
    opts.native_hz=hz;
    opts.output_hz=(uint32_t)flows->out_signal.rate;
    opts.channels=channels;
    opts.profile=(sox_dsd_decode_profile_t)p->options.profile;
    opts.level=(sox_dsd_decode_level_t)p->options.level;
    opts.bandwidth=(sox_dsd_decode_bandwidth_t)p->options.bandwidth;
  }
  if (!lsx_dsd_memory_fits(2*bytes+sizeof(*e)) || !(e=lsx_dsd_calloc(1,sizeof(*e)))) return NULL;
  e->flows=flows;e->channels=channels;e->frames=frames;
  e->pcm=lsx_dsd_malloc(bytes);e->ref=lsx_dsd_malloc(bytes);
  if (!e->pcm || !e->ref ||
      !lsx_dsd_f64_decode_lanes(&e->decoder,&opts,1,lane,lsx_dsd_graph_team())) {
    lsx_dsd_free(e->pcm);lsx_dsd_free(e->ref);lsx_dsd_free(e);
    return NULL;
  }
  lsx_dsd_memory_mark();
  return e;
}

/* One flow's words to the graph, as pcm_convert and reference_convert. */
static void engine_convert(lsx_dsdpcm_engine *e,unsigned c,sox_sample_t *out,size_t n)
{
  const unsigned channels=e->channels;
  sox_effect_t *effect=&e->flows[c];
  lsx_dsdpcm_private *priv=effect->priv;
  sox_sample_t dummy_clips=0;
  double most=priv->max_preclip;
  uint64_t clips=0;
  size_t i;
  SOX_SAMPLE_LOCALS;
  for (i=0;i<n;++i) {
    const double x=e->pcm[i*channels+c],r=e->ref[i*channels+c],magnitude=fabs(x);
    sox_sample_t *to=&out[2*i*channels+c];
    if (magnitude>most) most=magnitude;
    clips+=x>=1. || x< -1.;
    *to=SOX_FLOAT_64BIT_TO_SAMPLE(x,effect->clips);
    to[channels]=r==x?*to:SOX_FLOAT_64BIT_TO_SAMPLE(r,dummy_clips);
  }
  (void)dummy_clips;
  priv->max_preclip=most;priv->graph_clips+=clips;
}

/* The graph gets full blocks, whatever the decoder's read-ahead: what comes
 * after it sees the same blocks, and fails or ends at the same place, for
 * every thread count. */
int lsx_dsdpcm_engine_flow(lsx_dsdpcm_engine *e,const sox_sample_t *ibuf,sox_sample_t *obuf,
    size_t *in_frames,size_t *out_frames)
{
  const lsx_dsdpcm_private *options=e->flows->priv;
  const size_t room=min(*out_frames,e->frames),offered=ibuf?*in_frames:0,ch=e->channels;
  size_t used=0,made,i;
  sox_dsd_status_t rc=SOX_DSD_NEED_OUTPUT;
  unsigned c;
  if (ibuf) *in_frames=0;
  *out_frames=0;
  if (!room) return SOX_SUCCESS;
  if (e->failed) return LSX_EFF_FATAL;
  while (e->have<room && (ibuf?used<offered:!e->done)) {
    size_t n=offered-used;
    made=room-e->have;
    rc=ibuf?lsx_dsd_f64_decode_process_ref(&e->decoder,ibuf+used*ch,&n,
            e->pcm+e->have*ch,e->ref+e->have*ch,&made):
        lsx_dsd_f64_decode_finish_ref(&e->decoder,e->pcm+e->have*ch,e->ref+e->have*ch,&made);
    if (rc!=SOX_DSD_NEED_OUTPUT && rc!=SOX_DSD_NEED_INPUT && rc!=SOX_DSD_DONE) {
      lsx_fail("dsdpcm: binary64 stream failed (%d)",(int)rc);
      e->failed=1;return LSX_EFF_FATAL;
    }
    if (ibuf) used+=n;
    else e->done=rc==SOX_DSD_DONE;
    e->have+=made;
  }
  if (ibuf) *in_frames=used;
  if (e->have<room && !e->done) return SOX_SUCCESS;
  made=min(e->have,room);
  if (!(lsx_dsd_abs_max(e->pcm,made*ch,0.)<1.)) {
    const double *x=e->pcm;
    for (i=0;i<made*ch;++i)
      if (!isfinite(x[i]) || (options->options.clip==LSX_DSD_CLIP_ERROR && (x[i]>=1. || x[i]< -1.))) {
        /* The first excursion in stream order. The flows' records hold
         * what comes before it, and it. */
        const double magnitude=fabs(x[i]);
        lsx_dsdpcm_private *p;
        made=i/ch;c=(unsigned)(i%ch);
        p=e->flows[c].priv;
        e->failed=1;
        for (i=0;i<ch;++i) engine_convert(e,(unsigned)i,obuf,made);
        e->taken+=made;
        if (!isfinite(magnitude)) {
          lsx_fail("dsdpcm: nonfinite reconstructed sample (channel %lu)",(unsigned long)c);
          return LSX_EFF_FATAL;
        }
        if (magnitude>p->max_preclip) p->max_preclip=magnitude;
        ++p->graph_clips;
        lsx_fail("dsdpcm: --dsd-clip error: channel %lu, sample magnitude %.9g",(unsigned long)c,magnitude);
        return LSX_EFF_FATAL;
      }
  }
  for (c=0;c<ch;++c) engine_convert(e,c,obuf,made);
  e->taken+=made;
  if (e->have-=made) {
    memmove(e->pcm,e->pcm+made*ch,e->have*ch*sizeof(*e->pcm));
    memmove(e->ref,e->ref+made*ch,e->have*ch*sizeof(*e->ref));
  }
  *out_frames=made;
  return e->done && !e->have?SOX_EOF:SOX_SUCCESS;
}

static uint64_t graph_native;          /* lsx_dsd_graph_stopped */
static int graph_stopped;

void lsx_dsdpcm_engine_destroy(lsx_dsdpcm_engine *e)
{
  unsigned c;
  uint64_t native=0;
  if (!e) return;
  lsx_dsd_f64_decode_quiesce(&e->decoder);
  /* Report a stream that stopped early at the PCM that the graph took. */
  if ((!e->done || e->have || e->failed) && lsx_dsd_count_convert(e->taken,
        e->decoder.options.output_hz,e->decoder.options.native_hz,&native)) {
    for (c=0;c<e->channels;++c)
      lsx_dsd_decoder_report_at(((lsx_dsdpcm_private *)e->flows[c].priv)->decoder,native,e->taken);
    graph_stopped=1;graph_native=native;
  }
  lsx_dsd_f64_decode_destroy(&e->decoder);
  lsx_dsd_free(e->pcm);lsx_dsd_free(e->ref);lsx_dsd_free(e);
}

int lsx_dsd_graph_stopped(uint64_t *native)
{
  const int stopped=graph_stopped;
  *native=graph_native;graph_stopped=0;
  return stopped;
}

/* One team per job, as for the binary64 runners. */
static lsx_dsd_team *graph_team;
static int graph_team_made;
lsx_dsd_team *lsx_dsd_graph_team(void)
{
  if (!graph_team_made) {
    graph_team_made=1;
    graph_team=lsx_dsd_team_create(lsx_dsd_team_threads());
    if (sox_globals.use_threads)
      lsx_report("DSD decode: %u thread(s)",lsx_dsd_team_size(graph_team));
  }
  return graph_team;
}
void lsx_dsd_graph_team_end(void)
{
  lsx_dsd_team_destroy(graph_team);
  graph_team=NULL;graph_team_made=0;
}

int lsx_dsdpcm_stop(sox_effect_t *effect)
{
  lsx_dsdpcm_private *priv=effect->priv;
  if (priv->graph_clips)
    lsx_warn("dsdpcm: clipped %" PRIu64 " graph samples (channel %lu, max magnitude %.9g)",
        priv->graph_clips,(unsigned long)effect->flow,priv->max_preclip);
  lsx_dsd_report_note_decode(priv->decoder,priv->options.profile,
      priv->options.level,priv->graph_clips,priv->max_preclip);
  reference_destroy(priv);
  sox_dsd_decoder_destroy(priv->decoder);
  priv->decoder=NULL;
  return SOX_SUCCESS;
}
