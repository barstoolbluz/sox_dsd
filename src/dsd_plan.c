/* Domain planning is a pure, pre-output operation.  In particular, it does not
 * call an effect's start(): those functions can allocate state and change I/O.
 * The returned plan owns only its arrays and borrows static effect names.
 */
#include "sox_i.h"
#include "dsd.h"
#include "dsd_coremath_gain.h"
#include "dsd_kernels.h"
#include "effects_f64.h"
#include "pcmdsd.h"
#include "dsd_sdm7.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <math.h>
#include <stdarg.h>

/* Binary64 DSD decode is available at every native rate that has a
 * reconstruction front end (DSD64..DSD1024). The former DSD64/DSD128-only
 * limit dated from before the DSD256/512/1024 encoders were rebuilt. */
static int f64_decode_rate(double rate)
{
  return rate > 0. && rate <= 4294967295. && (double)(uint32_t)rate == rate &&
      lsx_dsd_frontend_profile_find((uint32_t)rate, LSX_DSD_PROFILE_MASTERING) != NULL;
}

static int fail(char *dst, size_t n, char const *fmt, ...)
{
  va_list ap;
  if (dst && n) {
    va_start(ap,fmt);
    vsnprintf(dst,n,fmt,ap);
    va_end(ap);
  }
  return 0;
}

static int is(char const *x, char const *y) {return x && y && !strcmp(x,y);}
static int is_parallel(lsx_dsd_combine c) {return c >= LSX_DSD_COMBINE_MIX;}

static int native_identity(lsx_dsd_effect_spec const *e, unsigned channels)
{
  return (is(e->name,"channels") && e->out_channels == channels) ||
         (is(e->name,"remix") && e->native_permutation &&
          e->out_channels == channels);
}

static int native_step(lsx_dsd_effect_spec const *e, unsigned channels)
{
  return is(e->name,"trim") || is(e->name,"dsdstat") ||
         native_identity(e,channels);
}

static int append(lsx_dsd_plan *p, char const *name, lsx_dsd_domain before,
    lsx_dsd_domain after, double inrate, double outrate,
    unsigned inchan, unsigned outchan, int implicit, int input_index, double ref)
{
  lsx_dsd_plan_step *s;
  if (p->step_count >= p->step_capacity) return 0;
  s=&p->steps[p->step_count++];
  s->name=name; s->before=before; s->after=after;
  s->rate_before=inrate; s->rate_after=outrate;
  s->channels_before=inchan; s->channels_after=outchan;
  s->implicit=implicit; s->input_index=input_index; s->reference=ref;
  s->gain_factor=1.;
  return 1;
}

/* Reproduce add_effects() endpoint conversions without starting any effect.
 * For ordinary PCM downmix, convert channels before sample rate; upmix does
 * the reverse. DSD graphs retain their historical rate-first planning. */
static int append_pcm_output_auto(lsx_dsd_plan *p, lsx_dsd_domain domain,
    double *rate, unsigned *channels, double target_rate,
    unsigned target_channels, double ref, int downmix_first)
{
  if (downmix_first && target_channels && target_channels < *channels) {
    if (!append(p,"implicit_pcm_channels",domain,domain,*rate,*rate,
          *channels,target_channels,1,-1,ref)) return 0;
    *channels=target_channels;
    p->layout_identity_preserved=0;
  }
  if (target_rate && *rate != target_rate) {
    if (!append(p,"implicit_pcm_rate",domain,domain,*rate,target_rate,
          *channels,*channels,1,-1,ref)) return 0;
    *rate=target_rate;
    p->trim_native_seek=0;
  }
  if (target_channels && target_channels != *channels) {
    if (!append(p,"implicit_pcm_channels",domain,domain,*rate,*rate,
          *channels,target_channels,1,-1,ref)) return 0;
    *channels=target_channels;
    p->layout_identity_preserved=0;
  }
  return 1;
}

void lsx_dsd_plan_free(lsx_dsd_plan *p)
{
  if (p) {
    lsx_dsd_free(p->inputs); lsx_dsd_free(p->steps);
    memset(p,0,sizeof(*p));
  }
}

static int resolve_decode(lsx_dsd_plan *p, const lsx_dsd_policy *policy,
    uint32_t native_rate,
    lsx_dsd_decode profile, lsx_dsd_level level,
    double destination, lsx_dsd_bandwidth bandwidth,
    char *error, size_t n)
{
  double pass, stop, intermediate, effective;
  lsx_dsd_rate const *rate=lsx_dsd_rate_find(native_rate);
  if (policy->decode_pinned_native_hz && policy->decode_pinned_native_hz != native_rate)
    return fail(error,n,"pinned --decode ID is for a different native DSD clock (%u Hz, expected %u Hz)",
        native_rate,policy->decode_pinned_native_hz);
  if (!rate || !(rate->capabilities & LSX_DSD_RECONSTRUCT))
    return fail(error,n,"no qualified decoder rate for native DSD %u Hz",native_rate);
  if (!lsx_dsd_profile_edges(native_rate,profile,&pass,&stop,&intermediate))
    return fail(error,n,"no decoder profile for %u Hz",native_rate);
  if (destination && destination != intermediate) {
    uint32_t requested;
    if (!lsx_dsd_integer_rate(destination,&requested) ||
        !lsx_dsd_pcm_rate_supported(requested))
      return fail(error,n,"new-profile PCM rate must be an exact supported integer Hz (got %.9g)",destination);
  }
  effective=destination ? lsx_dsd_effective_bandwidth(pass,intermediate,destination) : pass;
  if (bandwidth == LSX_DSD_BANDWIDTH_STRICT && effective + 1e-9 < pass)
    return fail(error,n,"strict bandwidth rejects %.0f Hz PCM output: %.0f Hz profile passband reduces to %.3f Hz",
        destination,pass,effective);
  p->decoder_pass_hz=pass;
  p->decoder_stop_hz=stop;
  p->decoder_intermediate_hz=intermediate;
  p->effective_bandwidth_hz=effective;
  p->decoder_gain=level==LSX_DSD_LEVEL_SACD?2.:1.;
  p->decoder_id=lsx_dsd_frontend_profile_find(native_rate,profile)->canonical_id;
  p->needs_unimplemented_dsp=1;
  p->unavailable_reason="DSD reconstruction is scheduled for P06/P07/P08";
  return 1;
}

static int is_sdm7(const lsx_dsd_plan *p)
{
  const lsx_pcmdsd_profile *enc=lsx_pcmdsd_profile_find_id(p->encoder_native_hz,p->encoder_id);
  return enc && enc->sdm7;
}

static int is_sdm10(const lsx_dsd_plan *p)
{
  const lsx_pcmdsd_profile *enc=lsx_pcmdsd_profile_find_id(p->encoder_native_hz,p->encoder_id);
  return enc && enc->sdm10;
}

static int is_sdm12(const lsx_dsd_plan *p)
{
  /* The graph may end in PCM or DoP rather than a native writer. */
  const lsx_pcmdsd_profile *enc=lsx_pcmdsd_profile_find_id(p->encoder_native_hz,p->encoder_id);
  return enc && enc->sdm12;
}

/* Resolve aliases and exact versioned IDs consistently for both selection
 * and conflict checking. Each selector retains its own native-clock pin. */
static const char *effective_encode_id(lsx_dsd_encode profile, uint32_t hz,
    lsx_precision_policy precision, uint32_t pinned_native_hz)
{
  if (precision==LSX_PRECISION_64 && hz==45158400u &&
      profile==LSX_DSD_ENCODE_MASTERING && !pinned_native_hz)
    return lsx_pcmdsd_f64_profile_find(hz)->id;
  return lsx_dsd_encode_id(profile,hz);
}

static int resolve_encode(lsx_dsd_plan *p, uint32_t pinned_native_hz,
    uint32_t hz, lsx_precision_policy precision,
    lsx_dsd_encode profile, const char *option, char *error, size_t n)
{
  lsx_dsd_rate const *r=lsx_dsd_rate_find(hz);
  if (pinned_native_hz && pinned_native_hz != hz)
    return fail(error,n,"versioned %s ID requires %s (%u Hz); requested native clock %u Hz",
        option,lsx_dsd_rate_find(pinned_native_hz) ?
        lsx_dsd_rate_find(pinned_native_hz)->name : "its pinned rate",
        pinned_native_hz,hz);
  if (!r || !(r->capabilities & LSX_DSD_MODULATE))
    return fail(error,n,"no supported composite DSD encoder at %u Hz",hz);
  p->encoder_native_hz=hz;
  p->encoder_id=effective_encode_id(profile,hz,precision,pinned_native_hz);
  if (!p->encoder_id) {
    char rates[128];
    return fail(error,n,"%s %s supports %s; requested native clock %u Hz",
        option,lsx_dsd_encode_name(profile),lsx_dsd_encode_rates(profile,rates,sizeof(rates)),hz);
  }
  {
    const lsx_pcmdsd_profile *enc=lsx_pcmdsd_profile_find_id(hz,p->encoder_id);
    if (!enc || !(enc==lsx_pcmdsd_profile_find(hz)?lsx_pcmdsd_qualified(hz):lsx_pcmdsd_profile_selectable(enc))) {
      p->needs_unimplemented_dsp=1;
      p->unavailable_reason="composite profile is unqualified; qualification evidence blocks activation";
    }
  }
  return 1;
}

/* A force is checked only for a family whose P11 context will exist. Use
 * the SAME dispatcher as context creation, including runtime CPU capability
 * and documented/compatibility environment precedence. */
static int check_kernel(enum lsx_dsd_kernel_family family, char const *requested,
    char *error, size_t n)
{
  const lsx_dsd_kernel *selected=NULL;
  int rc=lsx_dsd_kernel_select(family,requested,&selected);
  if (!rc) return 1;
  return fail(error,n,"requested DSD %s kernel tier is %s",
      family==LSX_DSD_FIR?"FIR":"SDM",
      rc==-2?"unavailable on this CPU/build":"unknown or unimplemented");
}

/* An explicit leading decoder is a configuration for per-input reconstruction
 * whenever file gain or the combiner makes that reconstruction mandatory.
 * Check precedence once, before choosing the common PCM clock. */
static int decoder_selection(lsx_dsd_plan_spec const *spec,
    lsx_dsd_effect_spec const *e, lsx_dsd_decode *decoder,
    lsx_dsd_level *level, char *error, size_t n)
{
  if (e->dsd.profile_specified && spec->policy.decode_specified &&
      e->dsd.profile!=spec->policy.decode)
    return fail(error,n,"conflicting --decode and dsdpcm -p selections");
  if (e->dsd.pinned_native_hz && spec->policy.decode_pinned_native_hz &&
      e->dsd.pinned_native_hz != spec->policy.decode_pinned_native_hz)
    return fail(error,n,"conflicting pinned --decode and dsdpcm -p native clocks");
  if (e->dsd.level_specified && spec->policy.level_specified &&
      e->dsd.level!=spec->policy.level)
    return fail(error,n,"conflicting --dsd-level and dsdpcm -l selections");
  *decoder=e->dsd.profile_specified?e->dsd.profile:spec->policy.decode;
  *level=e->dsd.level_specified?e->dsd.level:spec->policy.level;
  return 1;
}

/* Place automatically requested normalization in PCM, ahead of terminal
 * modulation.  Guard (-G) alone is conditional at runtime and does not imply
 * an unconditional gain effect. */
static int append_norm(lsx_dsd_plan_spec const *spec, lsx_dsd_plan *p,
    lsx_dsd_domain *domain, double *rate, double *ref, unsigned channels,
    lsx_dsd_decode decoder, lsx_dsd_level level, char *error, size_t n)
{
  if (*domain==LSX_DOP_TRANSPORT)
    return fail(error,n,"normalization cannot follow terminal DoP");
  if (*domain==LSX_DSD_NATIVE) {
    double before=*rate;
    if (spec->policy.mode==LSX_DSD_MODE_NATIVE)
      return fail(error,n,"native mode forbids PCM normalization");
    if (p->encode_count)
      return fail(error,n,"normalization after modulation requires an explicit dsdpcm boundary");
    if (!resolve_decode(p,&spec->policy,(uint32_t)*rate,decoder,level,0,
          spec->policy.bandwidth,error,n)) return 0;
    *rate=p->decoder_intermediate_hz;
    *domain=LSX_PCM_AUDIO;
    *ref=1./p->decoder_gain;
    ++p->graph_decode_count;
    p->trim_native_seek=0;
    if (!append(p,"implicit_dsdpcm",LSX_DSD_NATIVE,LSX_PCM_AUDIO,
          before,*rate,channels,channels,1,-1,*ref))
      return fail(error,n,"preflight step capacity exceeded");
  }
  if (!append(p,"auto_normalize",LSX_PCM_AUDIO,LSX_PCM_AUDIO,
        *rate,*rate,channels,channels,1,-1,*ref))
    return fail(error,n,"preflight step capacity exceeded");
  return 1;
}

int lsx_dsd_plan_build(lsx_dsd_plan_spec const *spec, lsx_dsd_plan *p,
    char *error, size_t n)
{
  size_t i, pending_explicit_decodes=0;
  int any_native=0, any_pcm=0, any_scaling=0, differing_native=0;
  int all_native=1, per_input_decode=0, leading_consumed=0;
  uint32_t native_rate=0, output_hz=0;
  unsigned channels=0;
  double rate=0, common_pcm_rate=0, largest_r=0, ref=.5;
  double pcm_target_rate=0;
  unsigned pcm_target_channels=0;
  int pcm_auto_before_dither=0;
  lsx_dsd_domain domain, requested_domain;
  lsx_dsd_decode decoder;
  lsx_dsd_level level;
  int explicit_encode=0, has_dop=0, norm_inserted=0;
  int explicit_dither_seen=0, norm_sdm_unavailable=0;
  int native_chain_only=1;
  if (error && n) error[0]=0;
  if (!spec || !p || !spec->inputs || !spec->input_count)
    return fail(error,n,"missing planner input");
  memset(p,0,sizeof(*p));
  decoder=spec->policy.decode;
  level=spec->policy.level;
  if (spec->input_count > (SIZE_MAX / sizeof(*p->inputs)) ||
      spec->effect_count > (SIZE_MAX - spec->input_count - 12) / 3)
    return fail(error,n,"planner input exceeds allocation bounds");
  p->inputs=lsx_dsd_calloc(spec->input_count,sizeof(*p->inputs));
  p->step_capacity=spec->effect_count*3+spec->input_count+12;
  p->steps=lsx_dsd_calloc(p->step_capacity,sizeof(*p->steps));
  if (!p->inputs || !p->steps) {
    lsx_dsd_plan_free(p);
    return fail(error,n,"out of memory allocating preflight plan");
  }
  p->input_count=spec->input_count;
  p->executable=1;
  p->layout_identity_preserved=1;
  p->trim_native_seek=1;
  for (i=0;i<spec->input_count;i++) {
    lsx_dsd_plan_input *in=&p->inputs[i];
    lsx_dsd_input_spec const *src=&spec->inputs[i];
    uint32_t exact;
    double pass,stop,r;
    in->native_rate=src->native_signal.rate;
    in->effective_rate=in->native_rate;
    in->channels=src->native_signal.channels;
    in->native_domain=src->encoding==SOX_ENCODING_DSD? LSX_DSD_NATIVE: LSX_PCM_AUDIO;
    in->effective_domain=in->native_domain;
    in->reference=in->native_domain==LSX_DSD_NATIVE?1.:.5;
    in->volume=src->input_volume;
    in->pcm64_reader_eligible=src->pcm64_reader_eligible;
    in->pcm64_source_kind=src->pcm64_source_kind;
    in->source_encoding=src->encoding;
    in->source_precision=src->native_signal.precision;
    if (!isfinite(in->volume)) return fail(error,n,"invalid input gain at input %lu",(unsigned long)i);
    if (!in->channels || !isfinite(in->native_rate) || in->native_rate<=0)
      return fail(error,n,"invalid input signal at index %lu",(unsigned long)i);
    if (in->native_domain==LSX_DSD_NATIVE) {
      lsx_dsd_rate const *d;
      if (!lsx_dsd_integer_rate(in->native_rate,&exact) ||
          !(d=lsx_dsd_rate_find(exact)) || !(d->capabilities & LSX_DSD_READ_NATIVE))
        return fail(error,n,"native DSD rate %.9g Hz has no enabled profile",in->native_rate);
      /* Retain the selected profile's PCM working clock for mixed graphs. */
      if (!lsx_dsd_profile_edges(exact,spec->policy.decode,&pass,&stop,&r))
        return fail(error,n,"no decoder profile for native DSD %u Hz",exact);
      largest_r=fmax(largest_r,r);
      any_native=1;
      if (!native_rate) native_rate=exact;
      if (native_rate!=exact) {
        differing_native=1;
        if (spec->combine==LSX_DSD_COMBINE_CONCAT)
          return fail(error,n,"native DSD clocks differ in a concatenation");
      }
    } else {
      all_native=0; any_pcm=1;
      if (!common_pcm_rate) common_pcm_rate=in->native_rate;
      else if (common_pcm_rate != in->native_rate)
        return fail(error,n,"PCM input rates differ: %.9g and %.9g Hz",common_pcm_rate,in->native_rate);
    }
    if (in->volume != 1) any_scaling=1;
    if (!src->layout_known) p->layout_identity_preserved=0;
  }

  if (differing_native && spec->output_native_capable &&
      !spec->requested_output_rate)
    return fail(error,n,"multiple native DSD clocks require an explicit native output rate");
  if (spec->combine==LSX_DSD_COMBINE_CONCAT && any_native) {
    for (i=1;i<spec->input_count;i++)
      if (p->inputs[i].native_domain!=p->inputs[0].native_domain ||
          p->inputs[i].channels!=p->inputs[0].channels ||
          p->inputs[i].native_rate!=p->inputs[0].native_rate)
        return fail(error,n,"native concatenation needs identical domains, rates and channels");
    if (!p->layout_identity_preserved)
      return fail(error,n,"native concatenation has unknown or conflicting channel identities");
  }
  /* Sequence segments are independently planned by the caller before output. */
  if (any_native && spec->policy.mode == LSX_DSD_MODE_NATIVE &&
      (any_scaling || is_parallel(spec->combine)))
    return fail(error,n,"native mode cannot scale/combine DSD pulses before the effects chain");

  for (i=0;i<spec->effect_count;i++) {
    lsx_dsd_effect_spec const *e=&spec->effects[i];
    if (is(e->name,"dop")) {
      if (has_dop++ || i+1!=spec->effect_count)
        return fail(error,n,"dop must occur exactly once, as the terminal effect");
    } else if (is(e->name,"dsdpcm")) {
      /* A reconstruction boundary makes an earlier trim PCM processing. */
      native_chain_only=0;
      ++pending_explicit_decodes;
    } else if (is(e->name,"pcmdsd") || is(e->name,"sdm") ||
               e->dither_precision_one) {
      ++explicit_encode;
      native_chain_only=0;
    } else if (!native_step(e,p->inputs[0].channels)) {
      native_chain_only=0;
    }
  }
  if (has_dop && !spec->output_dop_capable)
    return fail(error,n,"dop needs a lossless 24-bit PCM-capable transport destination");
  if (spec->output_is_null) requested_domain=has_dop?LSX_DOP_TRANSPORT:LSX_PCM_AUDIO;
  else if (spec->output_native_capable) requested_domain=LSX_DSD_NATIVE;
  else requested_domain=has_dop?LSX_DOP_TRANSPORT:LSX_PCM_AUDIO;
  if (has_dop && requested_domain!=LSX_DOP_TRANSPORT)
    return fail(error,n,"DoP requires a PCM transport output, not a native DSD container");
  if (!any_native && requested_domain==LSX_PCM_AUDIO) {
    /* These targets come from the selected writer's metadata-only format
     * resolution. The distinct requested_* fields still mean user options. */
    pcm_target_rate=spec->effective_pcm_output_rate?
        spec->effective_pcm_output_rate:spec->requested_output_rate;
    pcm_target_channels=spec->effective_pcm_output_channels?
        spec->effective_pcm_output_channels:spec->requested_output_channels;
  }
  if (!spec->output_native_capable && !spec->output_pcm_capable && !spec->output_is_null)
    return fail(error,n,"destination cannot encode the selected DSD/PCM format");
  if (requested_domain==LSX_PCM_AUDIO || spec->policy.normalizing ||
      (requested_domain==LSX_DSD_NATIVE && all_native &&
       ((spec->requested_output_rate && spec->requested_output_rate!=native_rate) ||
        (spec->requested_output_channels &&
         spec->requested_output_channels!=p->inputs[0].channels))))
    native_chain_only=0;
  if (spec->requested_output_rate &&
      !lsx_dsd_integer_rate(spec->requested_output_rate,&output_hz) && any_native)
    return fail(error,n,"DSD-related output rate must be an exact integer Hz");
  if (requested_domain == LSX_DSD_NATIVE) {
    if (!all_native && !output_hz) output_hz=2822400;
    if (all_native && !output_hz) output_hz=native_rate;
    /* P21: ask the capability table rather than refusing the two high rates
     * outright. The endpoint still has to be resolved first so a refusal,
     * if one comes, names the format the user actually asked for. */
    if (output_hz==22579200u || output_hz==45158400u) {
      lsx_dsd_endpoint endpoint=LSX_DSD_ENDPOINT_DSF;
      if ((spec->output_type && !lsx_strcasecmp(spec->output_type,"dff")) ||
          (spec->output_path && strlen(spec->output_path)>=4 &&
           !lsx_strcasecmp(spec->output_path+strlen(spec->output_path)-4,".dff")))
        endpoint=LSX_DSD_ENDPOINT_DFF;
      if (lsx_dsd_capability_check(output_hz,endpoint,
            LSX_DSD_OPERATION_WRITE)!=LSX_DSD_CAP_OK)
        return fail(error,n,"%s write at %u Hz unavailable: %s",
            lsx_dsd_endpoint_name(endpoint),output_hz,
            lsx_dsd_capability_description(output_hz,endpoint,LSX_DSD_OPERATION_WRITE));
    }
    if (!lsx_dsd_rate_find(output_hz) ||
        !(lsx_dsd_rate_find(output_hz)->capabilities & LSX_DSD_WRITE_NATIVE))
      return fail(error,n,"native DSD writer is disabled or unsupported at %u Hz",output_hz);
    p->native_output_hz=output_hz;
  } else if (requested_domain==LSX_DOP_TRANSPORT) {
    if (!all_native && !explicit_encode)
      return fail(error,n,"DoP requires native DSD or a terminal explicit modulator");
    /* The native clock is the one immediately before dop, not the original
     * source clock.  Resolve it when the terminal effect is visited. */
  }

  /* The input combiner operates before add_effects. Native DSD in parallel or
   * under file gain must be reconstructed into each input, not after mixing. */
  per_input_decode=any_native && (any_scaling || is_parallel(spec->combine) || any_pcm);
  if (any_pcm && any_native && !is_parallel(spec->combine))
    return fail(error,n,"serial concatenation cannot combine native DSD and PCM");
  if (any_native && per_input_decode) {
    if (spec->policy.mode==LSX_DSD_MODE_NATIVE)
      return fail(error,n,"native mode forbids per-input reconstruction");
    if (spec->effect_count && is(spec->effects[0].name,"dsdpcm")) {
      lsx_dsd_effect_spec const *e=&spec->effects[0];
      if (!decoder_selection(spec,e,&decoder,&level,error,n)) return 0;
      if (level==LSX_DSD_LEVEL_SACD &&
          (spec->policy.guarded || spec->policy.normalizing))
        return fail(error,n,"sacd reconstruction cannot be combined with automatic guard or normalization");
      if (e->dsd.pinned_native_hz) for (i=0;i<spec->input_count;i++)
        if (p->inputs[i].native_domain==LSX_DSD_NATIVE &&
            p->inputs[i].native_rate!=e->dsd.pinned_native_hz)
          return fail(error,n,"pinned decoder ID is for a different native DSD clock at input %lu",
              (unsigned long)i);
      if (any_pcm && e->dsd.rate_hz && e->dsd.rate_hz!=common_pcm_rate)
        return fail(error,n,"leading dsdpcm rate conflicts with the mixed PCM input clock");
      leading_consumed=1;
      --pending_explicit_decodes;
      if (!any_pcm && !e->dsd.rate_hz) {
        largest_r=0;
        for (i=0;i<spec->input_count;i++) {
          double pass,stop,r;
          if (!lsx_dsd_profile_edges((uint32_t)p->inputs[i].native_rate,
                decoder,&pass,&stop,&r))
            return fail(error,n,"no PCM working rate for leading dsdpcm");
          largest_r=fmax(largest_r,r);
        }
      }
    }
    rate=any_pcm?common_pcm_rate:leading_consumed && spec->effects[0].dsd.rate_hz?
        spec->effects[0].dsd.rate_hz:largest_r;
    { uint32_t common_rate;
    if (!lsx_dsd_integer_rate(rate,&common_rate) || !lsx_dsd_pcm_rate_supported(common_rate))
      return fail(error,n,"common DSD/PCM working rate must be a supported integer PCM Hz");
    }
    for (i=0;i<spec->input_count;i++) if (p->inputs[i].native_domain==LSX_DSD_NATIVE) {
      lsx_dsd_plan_input *in=&p->inputs[i];
      if (!resolve_decode(p,&spec->policy,(uint32_t)in->native_rate,decoder,level,rate,
          spec->policy.bandwidth,error,n)) return 0;
      in->effective_rate=rate;
      in->effective_domain=LSX_PCM_AUDIO;
      in->decoder_before_combiner=1;
      in->volume_consumed_by_decoder=1;
      in->decoder_gain=p->decoder_gain;
      in->decoder_id=p->decoder_id;
      in->decoder_pass_hz=p->decoder_pass_hz;
      in->decoder_stop_hz=p->decoder_stop_hz;
      in->effective_bandwidth_hz=p->effective_bandwidth_hz;
      in->reference=1./p->decoder_gain;
      ++p->input_decode_count;
      append(p,"input_dsdpcm",LSX_DSD_NATIVE,LSX_PCM_AUDIO,
          in->native_rate,rate,in->channels,in->channels,1,(int)i,in->reference);
    }
    domain=LSX_PCM_AUDIO;
    ref=any_pcm?.5:1./p->decoder_gain;

  } else {
    domain=p->inputs[0].native_domain;
    rate=p->inputs[0].native_rate;
    ref=domain==LSX_DSD_NATIVE?1.:.5;
  }
  channels=is_parallel(spec->combine) && spec->combine==LSX_DSD_COMBINE_MERGE ? 0:p->inputs[0].channels;
  for (i=0;i<spec->input_count;i++) if (is_parallel(spec->combine)) {
    if (spec->combine==LSX_DSD_COMBINE_MERGE) channels+=p->inputs[i].channels;
    else if (p->inputs[i].channels>channels) channels=p->inputs[i].channels;
  }
  if (is_parallel(spec->combine)) {
    if (any_pcm) ref=.5;
    p->layout_identity_preserved=0;
  }
  p->combiner_domain=domain;
  p->combiner_rate=rate;
  p->combiner_channels=channels;
  p->processing_rate=rate;
  if (per_input_decode) p->trim_native_seek=0;

  /* Leading explicit dsdpcm chooses the working rate. An ordinary 'rate'
   * never replaces an implicit DSD reconstruction and keeps its own options. */
  for (i=0;i<spec->effect_count;i++) {
    lsx_dsd_effect_spec const *e=&spec->effects[i];
    double before=rate;
    unsigned old_channels=channels;
    lsx_dsd_domain old_domain=domain;
    if (i==0 && leading_consumed) continue;
    /* add_effects() inserts automatic channels/rate before the first user
     * dither; that dither must see the final PCM clock and channel count. */
    if (!any_native && requested_domain==LSX_PCM_AUDIO &&
        is(e->name,"dither") && !pcm_auto_before_dither) {
      if (!append_pcm_output_auto(p,domain,&rate,&channels,pcm_target_rate,
            pcm_target_channels,ref,1))
        return fail(error,n,"preflight step capacity exceeded");
      pcm_auto_before_dither=1;
      before=rate;old_channels=channels;
    }
    /* SoX inserts automatic gain before explicit dither.  A modulator which
     * will not be followed by explicit reconstruction must also see the
     * requested PCM normalization before converting to one-bit samples.
     * Native-safe trailing effects do not delay that gain. */
    if (spec->policy.normalizing && !norm_inserted &&
        (is(e->name,"dither") ||
         ((is(e->name,"pcmdsd") || is(e->name,"sdm")) &&
          !pending_explicit_decodes))) {
      if (!append_norm(spec,p,&domain,&rate,&ref,channels,decoder,level,
            error,n)) return 0;
      norm_inserted=1;
      before=rate;old_domain=domain;
    }
    /* add_effects() inserts automatic gain before the first explicit dither,
     * but not before low-level sdm.  Until that placement is supported, an
     * opt-in plan that normalizes ahead of sdm must not execute a different
     * graph with the gain applied to one-bit samples after modulation. */
    if (is(e->name,"sdm") && spec->policy.normalizing &&
        norm_inserted && !explicit_dither_seen)
      norm_sdm_unavailable=1;
    if (is(e->name,"dsdpcm")) {
      if (domain!=LSX_DSD_NATIVE)
        return fail(error,n,"dsdpcm at effect %lu duplicates reconstruction or follows PCM",(unsigned long)(i+1));
      if (spec->policy.mode==LSX_DSD_MODE_NATIVE)
        return fail(error,n,"native mode forbids explicit dsdpcm");
      if (!decoder_selection(spec,e,&decoder,&level,error,n)) return 0;
      if (e->dsd.pinned_native_hz && e->dsd.pinned_native_hz!=(uint32_t)rate)
        return fail(error,n,"pinned decoder ID is for a different native DSD clock");
      if (level==LSX_DSD_LEVEL_SACD &&
          (spec->policy.guarded || spec->policy.normalizing))
        return fail(error,n,"sacd reconstruction cannot be combined with automatic guard or normalization");
      if (!e->dsd.rate_hz) {
        double pass,stop,intermediate;
        if (!lsx_dsd_profile_edges((uint32_t)rate,decoder,&pass,&stop,&intermediate))
          return fail(error,n,"no PCM working rate for explicit dsdpcm");
        rate=intermediate;
      } else rate=e->dsd.rate_hz;
      if (!resolve_decode(p,&spec->policy,(uint32_t)before,decoder,level,rate,
          spec->policy.bandwidth,error,n)) return 0;
      domain=LSX_PCM_AUDIO;ref=1./p->decoder_gain;
      ++p->graph_decode_count;
      p->trim_native_seek=0;
      append(p,e->name,old_domain,domain,before,rate,old_channels,channels,0,-1,ref);
      --pending_explicit_decodes;
    } else if (is(e->name,"pcmdsd") || is(e->name,"sdm") ||
               e->dither_precision_one) {
      int lowlevel=is(e->name,"sdm") || e->dither_precision_one;
      uint32_t target=e->dsd.rate_hz?e->dsd.rate_hz:
          (p->native_output_hz?p->native_output_hz:2822400);
      if (domain!=LSX_PCM_AUDIO)
        return fail(error,n,"%s at effect %lu duplicates modulation or follows native DSD",e->name,(unsigned long)(i+1));
      if (spec->policy.mode==LSX_DSD_MODE_NATIVE)
        return fail(error,n,"native mode forbids PCM-to-DSD modulation");
      if (e->dsd.pinned_native_hz && e->dsd.pinned_native_hz!=target)
        return fail(error,n,"versioned encoder ID is for a different native DSD clock");
      if (is(e->name,"pcmdsd") && e->dsd.pinned_native_hz &&
          spec->policy.encode_pinned_native_hz &&
          e->dsd.pinned_native_hz != spec->policy.encode_pinned_native_hz)
        return fail(error,n,"conflicting versioned --encode and pcmdsd -p native clocks");
      if (is(e->name,"pcmdsd") && e->dsd.profile_specified && spec->policy.encode_specified) {
        const char *local=effective_encode_id(e->dsd.encode,target,spec->precision,e->dsd.pinned_native_hz);
        const char *global=effective_encode_id(spec->policy.encode,target,spec->precision,spec->policy.encode_pinned_native_hz);
        char rates[128];
        if (!global) return fail(error,n,"--encode %s supports %s; requested native clock %u Hz",
            lsx_dsd_encode_name(spec->policy.encode),lsx_dsd_encode_rates(spec->policy.encode,rates,sizeof(rates)),target);
        if (!local) return fail(error,n,"pcmdsd -p %s supports %s; requested native clock %u Hz",
            lsx_dsd_encode_name(e->dsd.encode),lsx_dsd_encode_rates(e->dsd.encode,rates,sizeof(rates)),target);
        if (!is(local,global)) return fail(error,n,"conflicting --encode and pcmdsd -p selections");
      }
      if (lowlevel) {
        uint32_t current;
        if (spec->policy.encode_specified)
          return fail(error,n,"--encode selects a composite encoder; low-level %s uses its own unqualified modulator. Remove --encode or use pcmdsd",e->name);
        if (!lsx_dsd_integer_rate(rate,&current) || current!=target)
          return fail(error,n,"%s is a rate-preserving one-bit modulator: input %.9g Hz differs from native %u Hz; use an explicit rate effect",
              e->name,rate,target);
        if (!lsx_dsd_rate_find(target) ||
            !(lsx_dsd_rate_find(target)->capabilities & LSX_DSD_MODULATE))
          return fail(error,n,"unsupported native clock for low-level %s: %u Hz",e->name,target);
        if (is(e->name,"sdm") && !lsx_sdm_filter_valid_for_rate(e->sdm_filter_name,target))
          return fail(error,n,"sdm filter is not available at %u Hz",target);
        /* Neither legacy effect has a rate converter or mastering profile.
         * Both are already implemented; unlike composite pcmdsd they must
         * not manufacture a missing DSP stage or a mastering certificate. */
        p->encoder_id=is(e->name,"sdm")?"encode.legacy.sdm":
            "encode.legacy.dither-p1";
        p->encoder_filter_name=is(e->name,"sdm")?
            lsx_sdm_filter_selected_name(e->sdm_filter_name,target):
            lsx_sdm_filter_selected_name(NULL,target);
      } else {
        uint32_t integer_source;
        if (!lsx_dsd_integer_rate(rate,&integer_source))
          return fail(error,n,"pcmdsd requires integer source Hz; insert an explicit rate effect");
        if (spec->policy.encode_pinned_native_hz && spec->policy.encode_pinned_native_hz!=target)
          return fail(error,n,"versioned --encode ID is for a different native DSD clock");
        if (!resolve_encode(p,e->dsd.profile_specified?e->dsd.pinned_native_hz:spec->policy.encode_pinned_native_hz,
          target,spec->precision,
          e->dsd.profile_specified?e->dsd.encode:spec->policy.encode,
          e->dsd.profile_specified?"pcmdsd -p":"--encode",error,n)) return 0;
      }
      domain=LSX_DSD_NATIVE;
      rate=target;
      p->modulator_input_scale=lowlevel?1.:
          e->dsd.reference==LSX_DSD_REF_PCM?.5:
          e->dsd.reference==LSX_DSD_REF_DSD?1.:ref;
      ++p->encode_count;
      p->trim_native_seek=0;
      append(p,e->name,old_domain,domain,before,rate,old_channels,channels,0,-1,p->modulator_input_scale);
    } else if (is(e->name,"dop")) {
      if (spec->policy.normalizing && !norm_inserted && domain==LSX_DSD_NATIVE) {
        /* DoP is transport, so a requested PCM normalization cannot be
         * discarded at the native-to-transport boundary.  If no explicit
         * terminal modulator precedes it, schedule decode/normalize/encode
         * at this *current* DSD clock before packaging. */
        uint32_t target=(uint32_t)rate;
        if (!append_norm(spec,p,&domain,&rate,&ref,channels,decoder,level,
              error,n)) return 0;
        norm_inserted=1;
        if (!resolve_encode(p,spec->policy.encode_pinned_native_hz,target,spec->precision,spec->policy.encode,"--encode",error,n)) return 0;
        append(p,"implicit_pcmdsd",domain,LSX_DSD_NATIVE,rate,target,
            channels,channels,1,-1,ref);
        domain=LSX_DSD_NATIVE;
        rate=target;
        ++p->encode_count;
        p->modulator_input_scale=ref;
        p->trim_native_seek=0;
      }
      if (domain!=LSX_DSD_NATIVE)
        return fail(error,n,"dop requires native DSD at effect %lu",(unsigned long)(i+1));
      if (!lsx_dsd_integer_rate(rate,&p->native_output_hz))
        return fail(error,n,"DoP requires an exact uint32 native clock");
      if (lsx_dsd_capability_check(p->native_output_hz,
              LSX_DSD_ENDPOINT_DOP,LSX_DSD_OPERATION_TRANSPORT)!=LSX_DSD_CAP_OK)
        return fail(error,n,"DoP transport at %u Hz unavailable: %s",
            p->native_output_hz,
            lsx_dsd_capability_description(p->native_output_hz,
                LSX_DSD_ENDPOINT_DOP,LSX_DSD_OPERATION_TRANSPORT));
      if (spec->requested_output_rate && spec->requested_output_rate!=rate/16)
        return fail(error,n,"DoP output rate mismatch: native %.0f Hz needs %.0f Hz output",rate,rate/16);
      if (!lsx_dsd_dop_pcm_rate(p->native_output_hz,&output_hz))
        return fail(error,n,"DoP transport requires an exact native/16 PCM rate");
      rate=output_hz;
      domain=LSX_DOP_TRANSPORT;
      ++p->dop_count;
      p->trim_native_seek=0;
      append(p,e->name,old_domain,domain,before,rate,old_channels,channels,0,-1,ref);
    } else if (is(e->name,"dsdstat")) {
      if (domain!=LSX_DSD_NATIVE)
        return fail(error,n,"dsdstat is a native DSD pass-through only");
      append(p,e->name,old_domain,domain,before,rate,old_channels,channels,0,-1,ref);
    } else if (domain==LSX_DSD_NATIVE && native_step(e,channels) &&
        (native_chain_only || native_identity(e,channels))) {
      if (is(e->name,"remix") && !e->native_permutation)
        return fail(error,n,"native remix must be a pure channel permutation");
      append(p,e->name,domain,domain,rate,rate,channels,channels,0,-1,ref);
    } else {
      if (domain==LSX_DOP_TRANSPORT)
        return fail(error,n,"PCM effects cannot follow terminal DoP");
      if (domain==LSX_DSD_NATIVE) {
        if (p->encode_count)
          return fail(error,n,"PCM effect '%s' after modulation requires an explicit dsdpcm boundary",e->name);
        if (spec->policy.mode==LSX_DSD_MODE_NATIVE)
          return fail(error,n,"native mode forbids PCM effect '%s'",e->name);
        if (!resolve_decode(p,&spec->policy,(uint32_t)rate,decoder,level,0,
            spec->policy.bandwidth,error,n)) return 0;
        old_domain=domain;
        rate=p->decoder_intermediate_hz;
        domain=LSX_PCM_AUDIO;
        ref=1./p->decoder_gain;
    
        ++p->graph_decode_count;
        p->trim_native_seek=0;
        append(p,"implicit_dsdpcm",old_domain,domain,before,rate,old_channels,channels,1,-1,ref);
        before=rate;
        old_domain=domain;
      }
      if ((e->out_rate || (is(e->name,"rate") && spec->requested_output_rate)) &&
          (e->flags & SOX_EFF_RATE)) {
        double selected=e->out_rate?e->out_rate:spec->requested_output_rate;
        if (!isfinite(selected) || selected <= 0)
          return fail(error,n,"invalid effect rate for %s",e->name);
        rate=selected;
        if (any_native) {
          uint32_t pcm_rate;
          if (!lsx_dsd_integer_rate(rate,&pcm_rate) || !lsx_dsd_pcm_rate_supported(pcm_rate))
            return fail(error,n,"noninteger or unsupported PCM rate for %s: %.9g Hz",e->name,rate);
        }
      }
      if (e->out_channels && (e->flags & SOX_EFF_CHAN))
        channels=e->out_channels;
      if (((e->flags & SOX_EFF_MCHAN) && !e->native_permutation) ||
          ((e->flags & SOX_EFF_CHAN) && !native_identity(e,old_channels)))
        p->layout_identity_preserved=0;
      if (is(e->name,"synth")) ref=.5;
      append(p,e->name,old_domain,domain,before,rate,old_channels,channels,0,-1,ref);
    }
    if (is(e->name,"dither")) explicit_dither_seen=1;
  }

  /* Endpoint negotiation is independent of graph precision.  No synthetic
   * 1-bit 'PCM' destination is accepted as a native DSD writer. */
  if (requested_domain==LSX_DSD_NATIVE) {
    if (domain==LSX_DOP_TRANSPORT)
      return fail(error,n,"DoP transport cannot be written as native DSD");
    if (spec->policy.normalizing && !norm_inserted) {
      if (!append_norm(spec,p,&domain,&rate,&ref,channels,decoder,level,
            error,n)) return 0;
      norm_inserted=1;
    }
    if (domain==LSX_DSD_NATIVE && (rate != output_hz || channels !=
        (spec->requested_output_channels?spec->requested_output_channels:channels))) {
      double before=rate;
      if (p->encode_count) return fail(error,n,
          "explicit modulator output conflicts with the native output clock or channels; use matching -r/-c or an explicit dsdpcm boundary");
      if (spec->policy.mode==LSX_DSD_MODE_NATIVE)
        return fail(error,n,"native mode cannot change DSD rate or channels without reconstruction");
      if (!resolve_decode(p,&spec->policy,(uint32_t)rate,decoder,level,0,
          spec->policy.bandwidth,error,n)) return 0;
      rate=p->decoder_intermediate_hz;
      append(p,"implicit_dsdpcm",domain,LSX_PCM_AUDIO,before,
          rate,channels,channels,1,-1,1./p->decoder_gain);
      domain=LSX_PCM_AUDIO;
      ref=1./p->decoder_gain;
      ++p->graph_decode_count;p->trim_native_seek=0;
    }
    if (domain==LSX_PCM_AUDIO) {
      if (spec->policy.mode==LSX_DSD_MODE_NATIVE)
        return fail(error,n,"native mode forbids DSD modulation");
      /* The normal channels effect is PCM-only; encode the transformed
       * channels, never silently copy source DSD channel roles. */
      if (spec->requested_output_channels && spec->requested_output_channels!=channels) {
        append(p,"implicit_pcm_channels",domain,domain,rate,rate,channels,
            spec->requested_output_channels,1,-1,ref);
        channels=spec->requested_output_channels;
        p->layout_identity_preserved=0;
        p->trim_native_seek=0;
      }
      { uint32_t integer_source;
        if (!lsx_dsd_integer_rate(rate,&integer_source))
          return fail(error,n,"pcmdsd requires integer source Hz; insert an explicit rate effect");
      }
      if (!resolve_encode(p,spec->policy.encode_pinned_native_hz,output_hz,spec->precision,spec->policy.encode,"--encode",error,n)) return 0;
      append(p,"implicit_pcmdsd",domain,LSX_DSD_NATIVE,rate,output_hz,
          channels,channels,1,-1,ref);
      domain=LSX_DSD_NATIVE;rate=output_hz;
      ++p->encode_count;
      p->modulator_input_scale=ref;
      p->trim_native_seek=0;
    }
    if (rate!=output_hz)
      return fail(error,n,"terminal DSD clock disagrees with output: %.0f vs %u Hz",rate,output_hz);
    p->output_rate=output_hz;
    p->output_bits=1;
    p->output_encoding=SOX_ENCODING_DSD;
  } else if (requested_domain==LSX_DOP_TRANSPORT) {
    if (domain!=LSX_DOP_TRANSPORT)
      return fail(error,n,"terminal DoP effect was not resolved");
    p->output_rate=rate;
    p->output_bits=24;
    p->output_encoding=SOX_ENCODING_SIGN2;
  } else {
    double target_rate=any_native?spec->requested_output_rate:pcm_target_rate;
    unsigned target_channels=any_native?spec->requested_output_channels:pcm_target_channels;
    if (domain==LSX_DSD_NATIVE) {
      double dest=spec->requested_output_rate;
      if (p->encode_count) return fail(error,n,
          "PCM output after modulation requires an explicit dsdpcm boundary");
      if (spec->policy.mode==LSX_DSD_MODE_NATIVE)
        return fail(error,n,"native mode cannot write reconstructed PCM");
      if (!dest) {
        double pa,st,inter;
        if (!lsx_dsd_profile_edges((uint32_t)rate,decoder,&pa,&st,&inter))
          return fail(error,n,"no reconstruction working rate for %.0f Hz",rate);
        dest=inter;
      }
      if (!resolve_decode(p,&spec->policy,(uint32_t)rate,decoder,level,dest,
          spec->policy.bandwidth,error,n)) return 0;
      append(p,"implicit_dsdpcm",domain,LSX_PCM_AUDIO,rate,dest,
          channels,channels,1,-1,1./p->decoder_gain);
      domain=LSX_PCM_AUDIO;rate=dest;
      ref=1./p->decoder_gain;
      ++p->graph_decode_count;
      p->trim_native_seek=0;
    } else if (domain==LSX_DOP_TRANSPORT)
      return fail(error,n,"DoP output requires a lossless transport endpoint");
    if (target_rate && rate != target_rate && any_native) {
      uint32_t pcm_rate;
      if (!lsx_dsd_integer_rate(target_rate,&pcm_rate) ||
          !lsx_dsd_pcm_rate_supported(pcm_rate))
        return fail(error,n,"requested PCM output rate is not a supported integer Hz");
    }
    if (!pcm_auto_before_dither &&
        !append_pcm_output_auto(p,domain,&rate,&channels,target_rate,
            target_channels,ref,!any_native))
      return fail(error,n,"preflight step capacity exceeded");
    if (spec->policy.normalizing && !norm_inserted) {
      if (!append_norm(spec,p,&domain,&rate,&ref,channels,decoder,level,
            error,n)) return 0;
      norm_inserted=1;
    }
    p->output_rate=rate;
    p->output_bits=spec->requested_encoding.bits_per_sample?
        spec->requested_encoding.bits_per_sample:
        ((any_native || p->encode_count || p->graph_decode_count)?spec->fallback_bits:0);
    p->output_encoding=spec->requested_encoding.encoding?
        spec->requested_encoding.encoding:
        ((any_native || p->encode_count || p->graph_decode_count)?
            spec->fallback_encoding:SOX_ENCODING_SIGN2);
    if (p->output_bits==1)
      return fail(error,n,"one-bit PCM is not a native DSD output or DoP transport");
  }
  if (requested_domain==LSX_DOP_TRANSPORT &&
      spec->requested_output_channels && spec->requested_output_channels!=channels) {
    if (domain==LSX_DSD_NATIVE || domain==LSX_DOP_TRANSPORT)
      return fail(error,n,"native/DoP output channel count disagrees with planned graph");
  }
  if (spec->requested_encoding.encoding &&
      spec->requested_encoding.encoding != p->output_encoding)
    return fail(error,n,"explicit output encoding conflicts with %s endpoint",lsx_dsd_domain_name(domain));
  if (spec->requested_encoding.bits_per_sample &&
      p->output_bits && spec->requested_encoding.bits_per_sample != p->output_bits)
    return fail(error,n,"explicit output precision conflicts with %s endpoint",lsx_dsd_domain_name(domain));
  /* A requested attenuation must never silently apply to PCM-only output,
   * native bit-preserving copies, or unqualified low-level sdm effects. */
  if (spec->policy.sdm7_workers_specified && !is_sdm7(p))
    return fail(error,n,"--sdm7-workers requires the SDM-7 encoder");
  if (spec->policy.sdm12_workers_specified && !is_sdm12(p))
    return fail(error,n,"--sdm12-workers requires the SDM-12 encoder");
  if (spec->policy.headroom!=LSX_DSD_HEADROOM_NONE) {
    int composite=0;
    for (i=0;i<p->step_count;++i)
      if (is(p->steps[i].name,"pcmdsd") ||
          is(p->steps[i].name,"implicit_pcmdsd")) ++composite;
    if (!composite || composite!=p->encode_count)
      return fail(error,n,"--headroom and --auto-headroom require a composite PCM-to-DSD encoder");
  }
  if (spec->policy.mode==LSX_DSD_MODE_NATIVE && p->needs_unimplemented_dsp)
    return fail(error,n,"native mode does not permit DSD reconstruction/modulation");
  p->output_channels=channels;
  p->output_domain=domain;
  p->processing_rate=p->combiner_domain==LSX_DSD_NATIVE && p->graph_decode_count?
      p->decoder_intermediate_hz:p->combiner_rate;
  p->dsd_amplitude_per_pcm_unit=ref;
  if (p->encode_count && !p->modulator_input_scale)
    p->modulator_input_scale=ref;
  /* P08 activates the existing P07 decoder at either graph boundary.  The
   * private composite encoder, legacy decoder and diagnostic pass-through
   * remain unavailable; none may be mistaken for a mastering implementation. */
  if (p->needs_unimplemented_dsp) {
    int unsupported_encoder=p->encoder_id &&
        strcmp(p->encoder_id,"encode.legacy.sdm") &&
        strcmp(p->encoder_id,"encode.legacy.dither-p1") &&
        !(p->native_output_hz &&
          lsx_pcmdsd_profile_find_id(p->native_output_hz,p->encoder_id) &&
          (lsx_pcmdsd_profile_find_id(p->native_output_hz,p->encoder_id)==
           lsx_pcmdsd_profile_find(p->native_output_hz)?
           lsx_pcmdsd_qualified(p->native_output_hz):
           lsx_pcmdsd_profile_selectable(lsx_pcmdsd_profile_find_id(p->native_output_hz,p->encoder_id))));
    if (!unsupported_encoder && !p->dop_count &&
        p->executable) {
      p->needs_unimplemented_dsp=0;
      p->unavailable_reason=NULL;
    } else p->executable=0;
  }
  if (norm_sdm_unavailable) {
    p->executable=0;
    p->unavailable_reason="automatic normalization before low-level sdm is not supported by the current effects pipeline";
  }
  if (p->executable &&
      (p->input_decode_count || p->graph_decode_count) &&
      !check_kernel(LSX_DSD_FIR,spec->policy.kernel_fir,error,n)) return 0;
  /* Legacy low-level sdm and precision-one dither never instantiate the
   * composite P11 SDM kernel; their overrides must remain inert. */
  if (p->executable) for (i=0;i<p->step_count;++i)
    if (is(p->steps[i].name,"pcmdsd") ||
        is(p->steps[i].name,"implicit_pcmdsd")) {
      if (!check_kernel(LSX_DSD_SDM,spec->policy.kernel_sdm,error,n)) return 0;
      break;
    }
  return 1;
}

static void json_string(FILE *fp, char const *s)
{
  unsigned char const *c=(unsigned char const *)(s?s:"");
  fputc('"',fp);
  while (*c) {
    if (*c=='"'||*c=='\\') {fputc('\\',fp);fputc(*c,fp);}
    else if (*c<32) fprintf(fp,"\\u%04x",*c);
    else fputc(*c,fp);
    ++c;
  }
  fputc('"',fp);
}

void lsx_dsd_plan_json(FILE *fp, lsx_dsd_plan_spec const *spec, lsx_dsd_plan const *p)
{
  size_t i;
  char const *mode=spec->policy.mode==LSX_DSD_MODE_NATIVE?"native":
      spec->policy.mode==LSX_DSD_MODE_AUTO?"auto":"legacy";
  fprintf(fp,"{\n  \"schema\": \"sox.dsd.plan.v1\",\n  \"mode\": ");
  json_string(fp,mode);
  fprintf(fp,",\n  \"executable\": %s,\n  \"needs_unimplemented_dsp\": %s,\n  \"unavailable_reason\": ",
      (p->executable && !p->precision_refused)?"true":"false",p->needs_unimplemented_dsp?"true":"false");
  if (p->unavailable_reason) json_string(fp,p->unavailable_reason); else fputs("null",fp);
  fprintf(fp,",\n  \"policy\": {\"decode\": ");
  json_string(fp,spec->policy.decode==LSX_DSD_PROFILE_WIDEBAND?"wideband":"mastering");
  fprintf(fp,", \"encode\": ");
  /* Preserve the historical policy label for the exact v3 mastering IDs.
   * Their internal SDM8 selector still pins v3 if the default changes. */
  json_string(fp,lsx_dsd_encode_name(spec->policy.encode==LSX_DSD_ENCODE_SDM8 &&
      spec->policy.encode_pinned_native_hz?LSX_DSD_ENCODE_MASTERING:spec->policy.encode));
  if (is_sdm7(p))
    fprintf(fp,", \"sdm7_workers_requested\": %u",spec->policy.sdm7_workers);
  if (is_sdm12(p))
    fprintf(fp,", \"sdm12_workers_requested\": %u",spec->policy.sdm12_workers);
  fprintf(fp,", \"level\": ");
  json_string(fp,spec->policy.level==LSX_DSD_LEVEL_SACD?"sacd":"preserve");
  fprintf(fp,", \"clip\": ");
  json_string(fp,spec->policy.clip==LSX_DSD_CLIP_ERROR?"error":"warn");
  fprintf(fp,", \"headroom_mode\": ");
  json_string(fp,spec->policy.headroom==LSX_DSD_HEADROOM_AUTO?"auto":
      spec->policy.headroom==LSX_DSD_HEADROOM_FIXED?"fixed":"none");
  fprintf(fp,", \"headroom_db\": ");
  if (spec->policy.headroom==LSX_DSD_HEADROOM_FIXED)
    fprintf(fp,"%.17g",spec->policy.headroom_db);
  else fputs("null",fp);
  fprintf(fp,", \"bandwidth\": ");
  json_string(fp,spec->policy.bandwidth==LSX_DSD_BANDWIDTH_STRICT?"strict":"adapt");
  fprintf(fp,", \"layout_loss\": ");
  json_string(fp,spec->policy.layout_loss_warn?"warn":"error");
  fprintf(fp,", \"kernel_fir\": ");
  json_string(fp,spec->policy.kernel_fir?spec->policy.kernel_fir:"auto");
  fprintf(fp,", \"kernel_sdm\": ");
  json_string(fp,spec->policy.kernel_sdm?spec->policy.kernel_sdm:"auto");
  fprintf(fp,", \"guarded\": %s, \"normalizing\": %s, \"dither_disabled\": %s},\n",
      spec->policy.guarded?"true":"false",spec->policy.normalizing?"true":"false",
      spec->policy.dither_disabled?"true":"false");
  fprintf(fp,"  \"combiner\": {\"domain\": ");
  json_string(fp,lsx_dsd_domain_name(p->combiner_domain));
  fprintf(fp,", \"rate_hz\": %.9g, \"channels\": %u},\n",p->combiner_rate,p->combiner_channels);
  fprintf(fp,"  \"output\": {\"domain\": ");
  json_string(fp,lsx_dsd_domain_name(p->output_domain));
  fprintf(fp,", \"rate_hz\": %.9g, \"channels\": %u, \"bits_per_sample\": %u, \"encoding\": %d, \"requested_rate_hz\": ",
      p->output_rate,p->output_channels,p->output_bits,(int)p->output_encoding);
  if (spec->requested_output_rate) fprintf(fp,"%.9g",spec->requested_output_rate);
  else fputs("null",fp);
  fputs("},\n",fp);
  fprintf(fp,"  \"decoder\": {\"id\": ");
  if (p->decoder_id) json_string(fp,p->decoder_id); else fputs("null",fp);
  fprintf(fp,", \"gain\": %.17g, \"pass_hz\": %.9g, \"stop_hz\": %.9g, \"intermediate_hz\": %.9g, \"effective_bandwidth_hz\": %.9g},\n",
      p->decoder_gain,p->decoder_pass_hz,p->decoder_stop_hz,p->decoder_intermediate_hz,p->effective_bandwidth_hz);
  fprintf(fp,"  \"encoder\": {\"id\": ");
  if (p->encoder_id) json_string(fp,p->encoder_id); else fputs("null",fp);
  fprintf(fp,", \"modulator_input_scale\": %.17g, \"warning_clip_ceiling\": ",p->modulator_input_scale);
  {
    uint32_t hz=(is_sdm12(p) || is_sdm10(p) || is_sdm7(p))?p->encoder_native_hz:p->native_output_hz;
    const lsx_pcmdsd_profile *enc=hz?lsx_pcmdsd_profile_find_id(hz,p->encoder_id):NULL;
    /* Low-level modulation must not advertise a composite clip ceiling. */
    if (lsx_pcmdsd_profile_selectable(enc) && p->encoder_id &&
        !strcmp(enc->id,p->encoder_id) && !enc->sdm1024 && spec->policy.clip==LSX_DSD_CLIP_WARN)
      fprintf(fp,"%.17g",lsx_pcmdsd_profile_clip_ceiling(enc));
    else fputs("null",fp);
  }
  fputs(", \"planned_linear_gain\": ",fp);
  {
    uint32_t hz=(is_sdm12(p) || is_sdm10(p) || is_sdm7(p))?p->encoder_native_hz:p->native_output_hz;
    const lsx_pcmdsd_profile *enc=hz?lsx_pcmdsd_profile_find_id(hz,p->encoder_id):NULL;
    if (!lsx_pcmdsd_profile_selectable(enc) || !p->encoder_id ||
        strcmp(enc->id,p->encoder_id) || !p->executable ||
        spec->policy.headroom==LSX_DSD_HEADROOM_AUTO)
      fputs("null",fp);
    else if (spec->policy.headroom==LSX_DSD_HEADROOM_FIXED)
      fprintf(fp,"%.17g",dsd_coremath_gain_from_db(-spec->policy.headroom_db));
    else if (spec->policy.clip==LSX_DSD_CLIP_WARN && !enc->sdm1024)
      fprintf(fp,"%.17g",lsx_pcmdsd_profile_clip_ceiling(enc)/.5);
    else fputs("1",fp);
  }
  fputs(", \"lowlevel_filter\": ",fp);
  /* Current low-level SDM/dither filters have no certified mastering ID. */
  if (p->encoder_filter_name) json_string(fp,p->encoder_filter_name);
  else fputs("null",fp);
  if (p->encoder_id && (is_sdm12(p) || is_sdm10(p) || is_sdm7(p) || p->native_output_hz)) {
    const lsx_pcmdsd_profile *enc=lsx_pcmdsd_profile_find_id(
        (is_sdm12(p) || is_sdm10(p) || is_sdm7(p))?p->encoder_native_hz:p->native_output_hz,p->encoder_id);
    if (enc && !strcmp(enc->id,p->encoder_id)) {
      fprintf(fp,", \"qualified\": %s, \"working_hz\": %u, \"prefilter_design_hz\": %u, \"pass_hz\": %.9g, \"stop_hz\": %.9g, \"certificate_sha256\": ",
          enc->qualified?"true":"false",enc->working_hz,enc->working_hz,enc->pass_hz,enc->stop_hz);
      if (enc->certificate_sha256) json_string(fp,enc->certificate_sha256);
      else fputs("null",fp);
      if (enc->native_hz>=11289600 && !enc->sdm256_r5 && !enc->sdm512_r15)
        fputs(", \"front_end_stability\": \"not yet retested with 1.1.2 front end\"",fp);
      if (enc->sdm512_r15)
        fputs(", \"sdm512_candidate\": \"" LSX_SDM512_CANDIDATE_ID "\", \"sdm512_commit_samples\": 96",fp);
      if (enc->sdm1024)
        fputs(", \"sdm1024_candidate\": \"" LSX_SDM1024_ID "\", \"sdm1024_release_qualification\": \"pending\"",fp);
      if (enc->sdm7)
        fputs(", \"sdm7_controller\": \"" LSX_SDM7_CONTROLLER_ID "\", \"sdm7_release_qualification\": \"" LSX_SDM7_RELEASE_QUALIFICATION "\"",fp);
      if (enc->sdm10)
        fputs(", \"sdm10_candidate\": \"" LSX_SDM10_CANDIDATE_ID "\", \"sdm10_release_qualification\": \"owner-qualified\"",fp);
      if (enc->sdm12)
        fputs(", \"sdm12_release_qualification\": \"" LSX_SDM12_RELEASE_QUALIFICATION "\"",fp);
    }
  }
  fputs("},\n",fp);
  fprintf(fp,"  \"level_reference\": %.17g,\n",p->dsd_amplitude_per_pcm_unit);
  fprintf(fp,"  \"native_trim_seek\": %s,\n  \"layout_identity_preserved\": %s,\n",
      p->trim_native_seek?"true":"false",p->layout_identity_preserved?"true":"false");
  fprintf(fp,"  \"input_decoder_count\": %d,\n  \"graph_decoder_count\": %d,\n  \"encoder_count\": %d,\n  \"dop_count\": %d,\n",
      p->input_decode_count,p->graph_decode_count,p->encode_count,p->dop_count);
  fputs("  \"precision\": ",fp);
  lsx_dsd_precision_json(fp,p,spec->precision);
  fputs(",\n  \"inputs\": [\n",fp);
  for (i=0;i<p->input_count;i++) {
    lsx_dsd_plan_input const *in=&p->inputs[i];
    fprintf(fp,"    {\"index\": %lu, \"native_domain\": ",(unsigned long)i);
    json_string(fp,lsx_dsd_domain_name(in->native_domain));
    fprintf(fp,", \"effective_domain\": ");
    json_string(fp,lsx_dsd_domain_name(in->effective_domain));
    fprintf(fp,", \"native_rate_hz\": %.9g, \"effective_rate_hz\": %.9g, \"channels\": %u, \"volume\": %.17g, \"reference\": %.17g, \"decoder_gain\": %.17g, \"decoder_id\": ",
        in->native_rate,in->effective_rate,in->channels,in->volume,in->reference,in->decoder_gain);
    if (in->decoder_id) json_string(fp,in->decoder_id); else fputs("null",fp);
    fputs(", \"pcm64_source\": ",fp);
    if (in->pcm64_source_kind) json_string(fp,in->pcm64_source_kind);
    else fputs("null",fp);
    fprintf(fp,", \"pcm64_reader_eligible\": %s",in->pcm64_reader_eligible?"true":"false");
    fprintf(fp,", \"decoder_pass_hz\": %.9g, \"decoder_stop_hz\": %.9g, \"effective_bandwidth_hz\": %.9g, \"decoder_before_combiner\": %s, \"volume_consumed_by_decoder\": %s}%s\n",
        in->decoder_pass_hz,in->decoder_stop_hz,in->effective_bandwidth_hz,
        in->decoder_before_combiner?"true":"false",
        in->volume_consumed_by_decoder?"true":"false",i+1==p->input_count?"":",");
  }
  fputs("  ],\n  \"steps\": [\n",fp);
  for (i=0;i<p->step_count;i++) {
    lsx_dsd_plan_step const *s=&p->steps[i];
    fputs("    {\"name\": ",fp);json_string(fp,s->name);
    fputs(", \"before\": ",fp);json_string(fp,lsx_dsd_domain_name(s->before));
    fputs(", \"after\": ",fp);json_string(fp,lsx_dsd_domain_name(s->after));
    fprintf(fp,", \"rate_in_hz\": %.9g, \"rate_out_hz\": %.9g, \"channels_in\": %u, \"channels_out\": %u, \"implicit\": %s, \"input_index\": %d, \"reference\": %.17g, \"plain_fixed_gain\": %s, \"gain_factor\": ",
        s->rate_before,s->rate_after,s->channels_before,s->channels_after,
        s->implicit?"true":"false",s->input_index,s->reference,
        s->plain_fixed_gain?"true":"false");
    if (s->plain_fixed_gain) fprintf(fp,"%.17g",s->gain_factor); else fputs("null",fp);
    /* Native role mapping is a parser-proven property, not a guess from
     * unchanged channel counts. Do not promote a weighted remix. */
    fprintf(fp,", \"native_permutation\": %s",s->native_permutation?"true":"false");
    fputs(", \"native_permutation_map\": [",fp);
    if (s->native_permutation) {
      unsigned k;
      for (k=0;k<s->native_map_count;k++) {
        if (k) fputc(',',fp);
        fprintf(fp,"%u",s->native_map[k]);
      }
    }
    fputc(']',fp);
    fprintf(fp,"}%s\n",i+1==p->step_count?"":",");
  }
  fputs("  ]\n}\n",fp);
}

/* Phase 04 resolution is a nonexecuting capability decision. Never equate
 * structural eligibility with a compiled/qualified runner. In particular,
 * --precision=auto may not silently cross onto an unimplemented path. */
void lsx_dsd_precision_resolve(const lsx_dsd_plan_spec *spec, lsx_dsd_plan *p)
{
  size_t i, next_effect=0;
  const char *why=NULL;
  int has_dsd=0, pcm=0, transformed=0, arithmetic=0, permuted=0, decoded=0;
  if (!spec || !p) return;
  p->precision_graph=p->precision_graph_pairs=0;
  p->precision_requested=spec->precision;
  p->precision_compiled_capable=spec->arithmetic_compiled_capable;
  p->precision_runner_available=0; /* 05A PCM, 05B decode, 06A encode, 06B transcode. */
  for (i=0;i<spec->input_count;i++) {
    if (spec->inputs[i].encoding==SOX_ENCODING_DSD) has_dsd=1;
    else pcm=1;
    if (spec->inputs[i].input_volume!=1.) transformed=1;
  }
  if (p->input_decode_count || p->graph_decode_count || p->encode_count) {
    pcm=1;
    transformed=1;
  }
  if (p->output_domain==LSX_DSD_NATIVE || p->output_domain==LSX_DOP_TRANSPORT)
    has_dsd=1;
  p->precision_has_dsd=has_dsd;
  p->precision_pcm_present=pcm;
  p->precision_header_feasible=p->output_domain!=LSX_PCM_AUDIO ||
      spec->output_wav_header_feasible;
  p->precision_endpoint_quantization=p->output_domain==LSX_DSD_NATIVE?
      (p->encode_count?"one-bit DSD modulation":"none (native DSD bit preservation)"):
      p->output_domain==LSX_DOP_TRANSPORT?"none (DoP transport)":
      p->output_encoding==SOX_ENCODING_FLOAT?
      (p->output_bits==64?
        (spec->output_pcm64_wav_capable?"binary64 WAV endpoint":"binary64 floating-point endpoint"):
        (spec->output_pcm64_wav_capable?"binary32 WAV rounding":"binary32 floating-point endpoint rounding")):
      "integer PCM endpoint quantization";
  p->precision_descriptor_status=spec->output_path_status?
      spec->output_path_status:
      "not acquired; actual descriptor and seekability unresolved";
  p->precision_route=pcm?"legacy-effects":"legacy-bitstream";
  p->precision_engine=pcm?"sox_sample_t.int32":"none";
  /* Source order is the domain planner's order; derive gain properties
   * from the original parsed effect occurrences, never combine their values. */
  for (i=0;i<p->step_count;i++) {
    lsx_dsd_plan_step *step=&p->steps[i];
    if (!step->implicit && step->input_index == -1) {
      while (next_effect<spec->effect_count &&
          !is(step->name,spec->effects[next_effect].name)) ++next_effect;
      if (next_effect<spec->effect_count) {
        step->plain_fixed_gain=spec->effects[next_effect].plain_fixed_gain;
        step->gain_factor=spec->effects[next_effect].gain_factor;
        step->native_permutation=spec->effects[next_effect].native_permutation;
        if (step->native_permutation) {
          size_t j;
          for (j=0;j<spec->effects[next_effect].native_map_count;j++)
            if (spec->effects[next_effect].native_map[j]!=j) permuted=1;
          step->native_map_count=spec->effects[next_effect].native_map_count;
          memcpy(step->native_map,spec->effects[next_effect].native_map,
              step->native_map_count*sizeof(step->native_map[0]));
        }
        ++next_effect;
      }
    }
    if (is(step->name,"gain")) transformed=1;
  }
  if (!pcm) {
    p->precision_graph_eligible=1;
    p->precision_reason="no PCM arithmetic: native DSD/DoP bit-domain route retained";
    return; /* An unused strict binary64 request is not an error. */
  }
  if (spec->effect_chain_count>1)
    why="native binary64 requires one effects chain, no restart/newfile";
  else if (spec->input_count!=1 || (spec->combine!=LSX_DSD_COMBINE_SEQUENCE &&
      spec->combine!=LSX_DSD_COMBINE_CONCAT))
    why="binary64 requires exactly one input and no combiner";
  else if (spec->policy.guarded || spec->policy.normalizing)
    why="-G/--norm requires the conventional gain/normalization graph";
  else if (p->input_decode_count+p->graph_decode_count>1 || p->encode_count>1)
    why="binary64 supports at most one decoder and one composite encoder";
  else if ((p->input_decode_count || p->graph_decode_count) &&
      spec->inputs[0].encoding==SOX_ENCODING_DSD &&
      !f64_decode_rate(p->inputs[0].native_rate))
    why="binary64 DSD decoder has no reconstruction front end at this rate";
  else if (spec->inputs[0].encoding!=SOX_ENCODING_DSD &&
      !spec->inputs[0].pcm64_reader_eligible)
    why=spec->inputs[0].pcm64_source_kind?spec->inputs[0].pcm64_source_kind:
        "actual input handler/header has no native binary64 PCM capability";
  else if (p->output_domain==LSX_PCM_AUDIO && spec->output_pcm64_issue)
    why=spec->output_pcm64_issue;
  else if (p->output_domain==LSX_PCM_AUDIO && !spec->output_wav_header_feasible)
    why="the output format cannot state the requested rate, layout or encoding";
  else if (!spec->output_path_native_eligible)
    why=spec->output_path_status?spec->output_path_status:
        "native output destination is unavailable";
  else if (p->output_domain==LSX_DSD_NATIVE &&
      !spec->output_native64_dsd_capable)
    why="native binary64 DSD output requires DSF or DFF";
  else if (p->output_domain==LSX_DOP_TRANSPORT && !p->encode_count)
    why="binary64 DoP output requires a terminal composite encoder";
  else if (p->encode_count && p->native_output_hz!=2822400u &&
      p->native_output_hz!=5644800u && p->native_output_hz!=11289600u &&
      p->native_output_hz!=22579200u && p->native_output_hz!=45158400u)
    why="binary64 composite encoder is available only at DSD64, DSD128, DSD256, DSD512 and DSD1024 SDM-8";
  else if (p->encode_count && p->native_output_hz==45158400u &&
      !lsx_pcmdsd_f64_profile_supported(lsx_pcmdsd_profile_find_id(p->native_output_hz,p->encoder_id)))
    why="binary64 DSD1024 requires an SDM-8 controller; the legacy profile is available at precision 32";
  else if (p->encode_count && p->native_output_hz==11289600u &&
      !lsx_pcmdsd_f64_profile_supported(lsx_pcmdsd_profile_find_id(p->native_output_hz,p->encoder_id)))
    why="binary64 DSD256 requires the R5 mastering profile; v1 is not qualified";
  else if (p->encode_count && p->native_output_hz==22579200u &&
      !lsx_pcmdsd_f64_profile_supported(lsx_pcmdsd_profile_find_id(p->native_output_hz,p->encoder_id)))
    why="binary64 DSD512 requires the R15 mastering profile; v2 is not qualified";
  else if (p->encode_count &&
      (!p->encoder_id ||
       !lsx_pcmdsd_profile_selectable(lsx_pcmdsd_profile_find_id(p->native_output_hz,p->encoder_id))))
    why="native binary64 requires an available composite encoder";
  else if (p->output_domain==LSX_DSD_NATIVE && !p->encode_count)
    why="native DSD output requires a terminal composite encoder";
  /* A fixed gain and a pure permutation at the end have their own runners.
   * Every other effect goes through the binary64 effects chain. */
  if (p->output_channels!=p->inputs[0].channels || p->output_domain==LSX_DOP_TRANSPORT)
    p->precision_graph=1;
  for (i=0;!why && i<p->step_count;i++) {
    lsx_dsd_plan_step *step=&p->steps[i];
    const char *name=step->name;
    if (is(name,"dsdpcm") || is(name,"implicit_dsdpcm") || is(name,"input_dsdpcm")) decoded=1;
    else if (is(name,"pcmdsd") || is(name,"implicit_pcmdsd") || is(name,"dop")) continue;
    else if (is(name,"gain")) {
      if (!step->plain_fixed_gain)
        why="gain requires scanning, limiting or a non-finite factor";
      else if (!isfinite(step->gain_factor) || step->gain_factor<0)
        why="gain factor is not finite and nonnegative";
    } else if (is(name,"remix") || is(name,"channels")) {
      /* A pure channel permutation may precede the *implicit* decoder:
       * every certified DSD channel is independently reconstructed and the
       * same role permutation can be applied at the encoder PCM boundary. */
      if ((i+1<p->step_count && !is(p->steps[i+1].name,"implicit_pcmdsd") &&
           !is(p->steps[i+1].name,"pcmdsd") &&
           !(is(name,"remix") && step->native_permutation &&
             p->output_domain==LSX_DSD_NATIVE &&
             spec->inputs[0].encoding==SOX_ENCODING_DSD &&
             is(p->steps[i+1].name,"implicit_dsdpcm"))) ||
          step->channels_before!=step->channels_after ||
          (is(name,"remix") && !step->native_permutation)) p->precision_graph=1;
    } else if (is(name,"implicit_pcm_rate") || is(name,"implicit_pcm_channels") ||
        lsx_f64_effect_supported(name)) {
      if (step->after!=LSX_PCM_AUDIO)
        why="dither -p 1 is a low-level DSD encoder with no binary64 form";
      p->precision_graph=1;
      if (decoded && (is(name,"implicit_pcm_rate") || lsx_f64_effect_pairs(name)))
        p->precision_graph_pairs=1;
    } else why="conventional or unsupported effect in binary64 graph";
  }
  if (decoded && p->encode_count) p->precision_graph_pairs=1;
  /* The legacy effects builder also inserts dither for an effect-free
   * precision reduction; no named plan step records that conversion. */
  if (!why && p->output_domain==LSX_PCM_AUDIO &&
      sox_precision(p->output_encoding,p->output_bits)<24 &&
      !spec->policy.dither_disabled &&
      (transformed || spec->inputs[0].native_signal.precision>
        sox_precision(p->output_encoding,p->output_bits)))
    p->precision_graph=1; /* add_effects decides, by SoX's own rule */
  /* Graph shape, compiled arithmetic and runner availability are three
   * independent facts. An arithmetic-disabled build does not make an
   * otherwise supported graph structurally ineligible. */
  p->precision_graph_eligible=why==NULL;
  /* Phase 05A: no decoder, encoder, SRC or generic effects may enter the
   * actual private stream. Arithmetic capability is unnecessary ONLY when
   * both adapters and every graph step can transfer raw FLOAT64 words. */
  if (spec->input_count==1 && spec->inputs[0].encoding==SOX_ENCODING_FLOAT &&
      spec->inputs[0].pcm64_container_bits==64 &&
      spec->inputs[0].input_volume==1. &&
      p->output_encoding==SOX_ENCODING_FLOAT && p->output_bits==64)
    arithmetic=0;
  else arithmetic=1;
  if (p->precision_graph) arithmetic=1;
  for (i=0;i<p->step_count;i++)
    if (is(p->steps[i].name,"gain") &&
        (!p->steps[i].plain_fixed_gain || p->steps[i].gain_factor!=1.))
      arithmetic=1;
  p->precision_exact_identity=!arithmetic && !permuted;
  /* Every eligible native shape owns one real, bounded coordinator. A
   * composed DSD->PCM64->DSD path retains both independent timebases. */
  {
    int pcm_only=!has_dsd && !p->input_decode_count &&
        !p->graph_decode_count && !p->encode_count;
    int dsd_decode=has_dsd && spec->input_count==1 &&
        spec->inputs[0].encoding==SOX_ENCODING_DSD &&
        (p->input_decode_count+p->graph_decode_count)==1 &&
        !p->encode_count &&
        f64_decode_rate(p->inputs[0].native_rate);
    int pcm_to_dsd=spec->input_count==1 &&
        spec->inputs[0].encoding!=SOX_ENCODING_DSD &&
        !p->input_decode_count && !p->graph_decode_count &&
        p->encode_count==1 && p->output_domain==LSX_DSD_NATIVE &&
        spec->output_native64_dsd_capable &&
        p->encoder_id &&
        lsx_pcmdsd_f64_profile_supported(lsx_pcmdsd_profile_find_id(p->native_output_hz,p->encoder_id));
    int transcode=spec->input_count==1 &&
        spec->inputs[0].encoding==SOX_ENCODING_DSD &&
        (p->input_decode_count+p->graph_decode_count)==1 &&
        p->encode_count==1 && p->output_domain==LSX_DSD_NATIVE &&
        spec->output_native64_dsd_capable &&
        f64_decode_rate(p->inputs[0].native_rate) &&
        p->decoder_id && strcmp(p->decoder_id,"decode.legacy.generic") &&
        p->encoder_id &&
        lsx_pcmdsd_f64_profile_supported(lsx_pcmdsd_profile_find_id(p->native_output_hz,p->encoder_id));
    int dop=p->output_domain==LSX_DOP_TRANSPORT && p->encode_count==1 && p->encoder_id &&
        lsx_pcmdsd_f64_profile_supported(lsx_pcmdsd_profile_find_id(p->encoder_native_hz,p->encoder_id));
    p->precision_runner_available=!why &&
        (transcode || pcm_to_dsd || dop || ((pcm_only || dsd_decode) &&
         p->output_domain==LSX_PCM_AUDIO && !spec->output_pcm64_issue)) &&
        spec->input_count==1 &&
        (spec->arithmetic_compiled_capable || !arithmetic);
    if (spec->precision==LSX_PRECISION_64 && p->precision_runner_available) {
      p->precision_route=p->precision_graph?"native-binary64-graph":
          transcode?"native-binary64-transcode":
          pcm_to_dsd?"native-binary64-encode":"native-binary64-pcm";
      p->precision_engine="ieee754.binary64";
    }
  }
  p->precision_reason=why?why:!p->precision_runner_available?
      "native binary64 runner or required arithmetic capability is unavailable":
      "native binary64 PCM, decoder, composite encoder or transcode runner available";
  /* Legacy-auto is a deliberate product policy, not a failed native attempt.
   * No owner-approved release activation or executable native runner exists. */
  if (spec->precision==LSX_PRECISION_AUTO)
    p->precision_reason=has_dsd?
        "DSD native-auto not release-authorized; whole legacy graph selected":
        "ordinary PCM auto policy selects the historical legacy graph";
  if (spec->precision==LSX_PRECISION_32)
    p->precision_reason="explicit 32-bit legacy PCM policy";
  if (p->encode_count && p->native_output_hz==45158400u && spec->precision!=LSX_PRECISION_64) {
    const lsx_pcmdsd_profile *enc=lsx_pcmdsd_profile_find_id(p->native_output_hz,p->encoder_id);
    if (enc && enc->sdm1024) {
      p->executable=0;
      p->unavailable_reason="explicit DSD1024 SDM-8 requires --precision 64";
    }
  }
  if (spec->precision==LSX_PRECISION_64) {
    p->precision_refused=!p->precision_runner_available;
    if (p->precision_refused) {
      p->precision_route="refused-before-output";
      p->precision_engine="none";
    } else {
      /* The shape-selected route above is authoritative. */
      p->precision_reason=NULL;
    }
  }
}

/* Legacy integer file handlers deliver PCM codes without numerical loss in
 * sox_sample_t. FLAC's decoder uses the same left-aligned int32 carrier for
 * its supported depths; this is distinct from native binary64 eligibility. */
static int legacy_source_integer_exact(const lsx_dsd_plan_input *in)
{
  unsigned bits=in->source_precision;
  if (in->source_encoding==SOX_ENCODING_FLAC)
    return bits==8 || bits==16 || bits==24 || bits==32;
  return (in->source_encoding==SOX_ENCODING_SIGN2 ||
      in->source_encoding==SOX_ENCODING_UNSIGNED) && bits>0 && bits<=32;
}

void lsx_dsd_precision_json(FILE *fp, const lsx_dsd_plan *p,
    lsx_precision_policy policy)
{
  size_t i;
  fputs("{\"requested\":",fp);
  json_string(fp,policy==LSX_PRECISION_64?"64":
      policy==LSX_PRECISION_32?"32":"auto");
  fprintf(fp,",\"pcm_present\":%s,\"graph_eligible\":%s,"
      "\"arithmetic_capable\":%s,\"runner_available\":%s,\"refused\":%s,",
      p->precision_pcm_present?"true":"false",
      p->precision_graph_eligible?"true":"false",
      p->precision_compiled_capable?"true":"false",
      p->precision_runner_available?"true":"false",
      p->precision_refused?"true":"false");
  fputs("\"actual_route\":",fp);json_string(fp,p->precision_route?p->precision_route:"legacy-effects");
  fputs(",\"actual_pcm_engine\":",fp);json_string(fp,p->precision_engine?p->precision_engine:"sox_sample_t.int32");
  fputs(",\"fallback_or_refusal_reason\":",fp);
  if (p->precision_reason) json_string(fp,p->precision_reason); else fputs("null",fp);
  fprintf(fp,",\"binary64_pcm_processing\":%s,\"bit_exact_interchange\":%s",
      !p->precision_refused && !strcmp(p->precision_engine?p->precision_engine:"", "ieee754.binary64") ? "true":"false",
      !p->precision_pcm_present || (!p->precision_refused &&
          p->precision_exact_identity &&
          !strcmp(p->precision_engine?p->precision_engine:"", "ieee754.binary64")) ? "true":"false");
  fputs(",\"input_normalization\":[",fp);
  for (i=0;i<p->input_count;i++) {
    const lsx_dsd_plan_input *in=&p->inputs[i];
    if (i) fputc(',',fp);
    fputs("{\"source_kind\":",fp);
    json_string(fp,in->pcm64_source_kind?in->pcm64_source_kind:"unknown");
    fputs(",\"normalization\":",fp);
    if (p->precision_refused)
      json_string(fp,"not executed (pre-output refusal); native reader capability only");
    else if (p->precision_engine && !strcmp(p->precision_engine,"ieee754.binary64"))
      json_string(fp,in->native_domain==LSX_DSD_NATIVE ?
          "qualified public DSD reconstruction direct to binary64, without signed-int32 PCM" :
          in->source_encoding==SOX_ENCODING_FLOAT ?
          "native IEEE float binary64 words (FLOAT32 exactly widened)" :
          "native integer code normalized once by exact power-of-two scaling");
    else if (!p->precision_pcm_present)
      json_string(fp,"not applicable: native DSD/DoP bits preserved without PCM decode");
    else if (in->native_domain==LSX_DSD_NATIVE)
      json_string(fp,"DSD reconstruction by legacy decoder; no exact PCM source-code identity");
    else if (in->source_encoding==SOX_ENCODING_FLOAT)
      json_string(fp,"IEEE float through legacy signed int32: quantization, clipping and signed-zero loss possible");
    else if (legacy_source_integer_exact(in))
      json_string(fp,"input integer PCM codes exactly represented in legacy signed int32 carrier");
    else
      json_string(fp,"legacy signed int32 decode; original source exactness not established");
    fputs(",\"source_decode_exact\":",fp);
    if (p->precision_refused || !p->precision_pcm_present)
      fputs("null",fp);
    else if (p->precision_engine && !strcmp(p->precision_engine,"ieee754.binary64"))
      fputs(in->native_domain==LSX_DSD_NATIVE?"false":"true",fp);
    else if (in->native_domain==LSX_DSD_NATIVE ||
             in->source_encoding==SOX_ENCODING_FLOAT)
      fputs("false",fp);
    else fputs(legacy_source_integer_exact(in)?"true":"false",fp);
    fprintf(fp,",\"volume_factor\":%.17g,\"volume_consumed_by_decoder\":%s}",
        in->volume,in->volume_consumed_by_decoder?"true":"false");
  }
  fputc(']',fp);
  fputs(",\"endpoint_quantization\":",fp);
  json_string(fp,p->precision_endpoint_quantization?p->precision_endpoint_quantization:"unknown");
  fprintf(fp,",\"static_header_feasible\":%s",
      p->precision_header_feasible?"true":"false");
  fputs(",\"output_descriptor\":",fp);
  json_string(fp,p->precision_descriptor_status?p->precision_descriptor_status:"unresolved");
  fputs(",\"numeric_identity\":",fp);
  json_string(fp,p->precision_refused?"refused: no PCM engine executed":
      p->precision_engine && !strcmp(p->precision_engine,"ieee754.binary64")?
        (p->precision_exact_identity?"binary64 word-exact PCM identity":"binary64 ordered PCM transformations; no original-word identity claim"):
      p->precision_pcm_present?"legacy int32 boundaries; no binary64 identity claim":
      "PCM processing absent: exact DSD/DoP bit-domain transport");
  fputs(",\"available_backend\":",fp);
  json_string(fp,p->precision_compiled_capable?"ieee754 binary64 CPU":
      "identity-only binary64 word copy (arithmetic unavailable)");
  fputs(",\"selected_arithmetic_identity\":",fp);
  json_string(fp,p->precision_refused?"none (refused before output)":
      p->precision_engine && !strcmp(p->precision_engine,"ieee754.binary64")?
          "IEEE754 binary64 native interleaved PCM; no int32 interface":
      p->precision_pcm_present?"sox_sample_t signed int32 with historical effects":
      "none (bit-domain stream)");
  fputs(",\"ordered_boundaries\":[",fp);
  for (i=0;i<p->step_count;i++) {
    const lsx_dsd_plan_step *s=&p->steps[i];
    if (i) fputc(',',fp);
    fputs("{\"name\":",fp);json_string(fp,s->name);
    fputs(",\"engine\":",fp);
    json_string(fp,p->precision_refused?"not executed (pre-output refusal)":
        p->precision_engine && !strcmp(p->precision_engine,"ieee754.binary64")?
          "native interleaved IEEE754 binary64":
        (s->before==LSX_PCM_AUDIO || s->after==LSX_PCM_AUDIO)?
        "legacy int32 interface":"native bit symbols");
    fputs(",\"gain_factor\":",fp);
    if (is(s->name,"gain") && s->plain_fixed_gain) fprintf(fp,"%.17g",s->gain_factor);
    else fputs("null",fp);
    fputc('}',fp);
  }
  fputs("]}",fp);
}
