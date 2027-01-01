/* P10 composite mastering candidate.
 * All DSP between graph normalization and native decisions is binary64:
 * source -> R SRC -> centered non-decimating FIR at R -> native SRC -> scale.
 * Queues are bounded and carry no caller pointers. Native endpoints derive
 * from the original source count, never two independently rounded lengths.
 * A failure discards this call's output block and permanently latches. */
#include "sox_i.h"
#include "pcmdsd.h"
#include "dsd_stats.h"
#include "pcmdsd_coeffs.h"
#include "pcmdsd_coeffs_112.h"
#include "pcmdsd_guards.h"
#include "pcmdsd_v2_guards.h"
#include "pcmdsd_p20_guards.h"
#include "rate_internal.h"
#include "dsd_kernels.h"
#include "dsd_fir_batch.h"
#include "dsd_packed.h"
#include "dsd_resonator.h"
#include "dsd_coremath_gain.h"

#include "dsd_sdm12.h"
#include "dsd_sdm7.h"
#include "dsd_sdm_lanes.h"
#include "sdm10/sdm10.h"
/* R4 qualified opt_auto exposes this read-only dispatch query. */
extern const char *sdm10_perf_kernel(void);
#include <float.h>
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __SSE2__
#include <emmintrin.h>
#endif

#define PCMDSD_BATCH 256
#define PCMDSD_MAX_TAPS 117 /* of the profiles below */
#define PCMDSD_NATIVE_BATCH 512
/* Level policy follows the selected, qualified modulator, not a blanket
 * DSD rate rule. DSD64/128 use certified switched resonators with an input
 * theorem covering +/- (0.5 + 2^-28). A 0.45 stability-protection ceiling
 * is therefore unjustified. In warn mode, clip ONLY true excursions above
 * nominal SACD full scale (0.5), not ordinary samples in (0.45, 0.5].
 * The retained two-source-LSB tolerance and resonator's own exact admission
 * check still reject inputs outside the certified bound in strict mode.
 * Legacy SDM clocks retain their historical 0.45 protection. */
double lsx_pcmdsd_warn_clip_ceiling(uint32_t native_hz)
{
  const lsx_pcmdsd_profile *profile=lsx_pcmdsd_profile_find(native_hz);
  return lsx_pcmdsd_profile_clip_ceiling(profile);
}
/* A one-pass default has no programme-wide interpolated peak available.
 * Certified resonator clocks need no unconditional reduction: 0 dBFS PCM
 * maps to 0.5 nominal native input. Uncertified SDM clocks retain the
 * historical 0.9 linear cut; explicit headroom always overrides it. */
double lsx_pcmdsd_default_warn_gain(uint32_t native_hz)
{
  return lsx_pcmdsd_warn_clip_ceiling(native_hz)/.5;
}
/* P15 engineering acceptance (2026-10-19) applies to the former front end.
 * DSD64/128 retain those certified coefficients and their qualification.
 * The former DSD256 v1 modulator with the 1.1.2 FIR has not been
 * retested. The R5 replacement is qualified by the owner in Amendment 7. */
static const lsx_pcmdsd_profile profiles[] = {
  /* 2.0.0: DSD64 and DSD128 encode with the certified switched-resonator
   * modulators in resonator/, replacing the v1 sdm-8 recurrence outright.
   * The SRC and prefilter stay unchanged; the owner-approved Phase 01 level
   * policy removes v1's 0.9 gain / 0.45 protective clip ceiling. The 0.5
   * nominal-full-scale warn policy does not extend the certified envelope.
   * certificate_sha256 names the front-end coefficient manifest; the
   * modulator's certificate is lsx_dsd_resonator_identity(). */
  {LSX_DSD_V3_DSD64_ID,2822400,88200,20000,40000,
    lsx_pcmdsd_coeff_master64_256,61,NULL,1,LSX_PCMDSD_CERTIFICATE_SHA256,1,0,0,0,0,0,0,0},
  {LSX_DSD_V3_DSD128_ID,5644800,176400,30000,60000,
    lsx_pcmdsd_coeff_master128,77,NULL,1,LSX_PCMDSD_CERTIFICATE_SHA256,1,0,0,0,0,0,0,0},
  /* AM1: at DSD256+ only the FIR/front-end rate and pass/stop edges
   * change to 1.1.2. The v1/v2 SDM modulators and guards do not change.
   * P10 front-end certificate authenticates only unchanged DSD64/128. */
  /* AM7: same DSD256 front end, unity-gain direct controller.
   * The v1 row retains its historical guard and level policy for replay. */
  {LSX_DSD_R5_DSD256_ID,11289600,352800,60000,100000,
    lsx_dsd112_encoder_master256_1024,117,NULL,1,NULL,0,0,0,0,0,1,0,0},
  {LSX_DSD_V1_DSD256_ID,11289600,352800,60000,100000,
    lsx_dsd112_encoder_master256_1024,117,lsx_pcmdsd_guards[2],0,NULL,0,0,1,0,0,0,0,0},
  /* P21, 2026-10-23: the operator declared the high-rate evidence satisfied
   * and authorized both clocks. The former qualified profile at each was the v2
   * CLANS-7 recurrence, which passed training 17/17, verify 17, holdout
   * 36/36, cross-ISA and an uninterrupted 3,600-second nominal soak
   * with the OLD front end. Stability with the 1.1.2 FIR front end is
   * NOT YET RETESTED; the qualified flag stays for encoder availability.
   *
   * R15 is ordered first at DSD512, v2 first at DSD1024 deliberately: lsx_pcmdsd_profile_find()
   * returns the first row matching a rate, so this is what binds the rate and
   * what lsx_pcmdsd_create() will build.
   *
   * The v1 rows below it stay qualified=0 and remain reachable only by exact
   * id, for archived P17/P19 replay. They are NOT merely older: v1.dsd512
   * failed the sustained nominal gate at min28 6, and v1.dsd1024 is the
   * defective eighth order. Do not promote either without new evidence.
   *
   * certificate_sha256 names the coefficient manifest, not the modulator;
   * the changed 1.1.2 high-rate FIRs carry no historical P10 certificate. */
  {LSX_DSD_R15_DSD512_ID,22579200,352800,88200,148200,
    lsx_dsd112_encoder_master512,81,NULL,1,NULL,0,0,0,0,0,0,0,1},
  {LSX_DSD_V2_DSD512_ID,22579200,352800,88200,148200,
    lsx_dsd112_encoder_master512,81,lsx_pcmdsd_p20_guards,0,NULL,0,0,1,0,0,0,0,0},
  {"encode.mastering.v1.dsd512",22579200,176400,40000,80000,
    lsx_pcmdsd_coeff_master64_256,61,lsx_pcmdsd_guards[3],0,NULL,0,0,0,0,0,0,0,0},
  {LSX_DSD_V2_DSD1024_ID,45158400,705600,120000,200000,
    lsx_dsd112_encoder_master256_1024,117,lsx_pcmdsd_v2_guards,1,NULL,0,0,0,0,0,0,0,0},
  {"encode.mastering.v1.dsd1024",45158400,176400,40000,80000,
    lsx_pcmdsd_coeff_master64_256,61,lsx_pcmdsd_guards[4],0,NULL,0,0,0,0,0,0,0,0},
  /* Explicit only. The default lookup must keep returning the first row. */
  {lsx_dsd_encode_id_SDM12,LSX_DSD_ENCODE_HZ_SDM12,88200,20000,40000,
    lsx_pcmdsd_coeff_master64_256,61,NULL,0,LSX_PCMDSD_CERTIFICATE_SHA256,0,1,1,0,0,0,0,0},
  {lsx_dsd_encode_id_SDM10,LSX_DSD_ENCODE_HZ_SDM10,88200,20000,40000,
    lsx_pcmdsd_coeff_master64_256,61,NULL,1,LSX_PCMDSD_CERTIFICATE_SHA256,0,0,0,1,0,0,0,0},
  {lsx_dsd_encode_id_SDM7,LSX_DSD_ENCODE_HZ_SDM7,88200,20000,40000,
    lsx_pcmdsd_coeff_master64_256,61,NULL,0,LSX_PCMDSD_CERTIFICATE_SHA256,0,0,1,0,1,0,0,0},
  /* Single selected DSD1024 SDM-8; development admission pending qualification. */
  {lsx_dsd_encode_id_SDM1024,LSX_DSD_ENCODE_HZ_SDM1024,705600,120000,200000,
    lsx_dsd112_encoder_master256_1024,117,NULL,0,NULL,0,0,1,0,0,0,1,0}
};

double lsx_pcmdsd_profile_clip_ceiling(const lsx_pcmdsd_profile *profile)
{return profile && ((profile->qualified && profile->resonator) || profile->sdm12 ||
    profile->sdm10 || profile->sdm7 || profile->sdm256_r5 || profile->sdm1024 || profile->sdm512_r15) ? .5 : .45;}

int lsx_pcmdsd_f64_profile_supported(const lsx_pcmdsd_profile *p)
{return lsx_pcmdsd_profile_selectable(p) &&
    (p->native_hz==2822400u || p->native_hz==5644800u || p->sdm256_r5 || p->sdm1024 || p->sdm512_r15);}

typedef struct {
  lsx_rate_pair working[PCMDSD_BATCH],filtered[PCMDSD_BATCH],native[PCMDSD_NATIVE_BATCH];
  lsx_rate_pair legacy_input[PCMDSD_BATCH];
  lsx_dsd_int32_pair legacy_replay[PCMDSD_BATCH];
  double reference_ring[];
} pcmdsd_edge_pair;

struct lsx_pcmdsd {
  const lsx_pcmdsd_profile *profile;
  uint32_t input_hz;
  double scale, gain, envelope, clip_ceiling, bounds[8];
  int clip_overload, peak_only;
  double known; /* the largest magnitude of the words of this call, if is_known */
  int is_known;
  unsigned guarded, finishing, done, source_done;
  lsx_rate_f64_t *source, *interpolator;
  double *ring;
  pcmdsd_edge_pair *edge_pair;
  size_t head;
  int fir_avx;
  uint64_t fir_received, fir_produced, working_limit, native_limit;
  double working[PCMDSD_BATCH], filtered[PCMDSD_BATCH];
  size_t working_pos, working_n, filtered_pos, filtered_n;
  sdm_normal_t sdm; /* for a resonator profile only .frames is used */
  const lsx_dsd_kernel *sdm_kernel; /* context-owned, immutable */
  lsx_dsd_resonator resonator;
  lsx_sdm12_stream *sdm12;
  lsx_sdm7_stream *sdm7;
  sdm10_state sdm10;
  lsx_sdm256 sdm256;
  lsx_sdm512 sdm512;
  lsx_sdm1024 sdm1024;
  int sdm1024_paired;
  uint64_t native_received;
  /* Split operation (dsd_f64.c worker team): the front end up to the scaled
   * native words and the modulator run in different threads. The front end
   * owns every field above except the modulator states, sdm.frames and
   * modulated, which the modulator owns together with the report. Of the
   * report, the front end writes only input_frames and the clip count. */
  int split;
  lsx_rate_f64_blocks low;     /* lsx_pcmdsd_low, if it is in use */
  uint64_t modulated;
  sox_dsd_status_t front_error;
  lsx_pcmdsd_failure front_failure;
  double front_value,poison;   /* poison: the word that ends the front end */
  int poisoned;
  lsx_pcmdsd_report report;
  sox_dsd_status_t error;
  lsx_pcmdsd_stage_observer observer;
  void *observer_opaque;
  lsx_pcmdsd_admission_observer admitted;
  void *admitted_opaque;
};

const lsx_pcmdsd_profile *lsx_pcmdsd_profile_of(const lsx_pcmdsd *p)
{ return p ? p->profile : NULL; }
double lsx_pcmdsd_reference_scale(const lsx_pcmdsd *p)
{ return p ? p->scale : 0.; }

const char *lsx_pcmdsd_kernel_name(const lsx_pcmdsd *p)
{
  if (p && p->profile->resonator) return "resonator";
  if (p && p->profile->sdm10) return sdm10_perf_kernel();
  if (p && p->profile->sdm1024) return p->sdm1024_paired ? p->sdm1024.pair_backend : p->sdm1024.backend;
  if (p && p->profile->sdm256_r5) return p->sdm256.backend;
  if (p && p->profile->sdm512_r15) return p->sdm512.backend;
  if (p && p->sdm7) return lsx_sdm7_stream_backend(p->sdm7);
  if (p && p->sdm12) return lsx_sdm12_stream_backend(p->sdm12);
  return p && p->sdm_kernel ? p->sdm_kernel->name : NULL;
}

void lsx_pcmdsd_observe(lsx_pcmdsd *p, lsx_pcmdsd_stage_observer callback, void *opaque)
{
  if (p) {p->observer=callback;p->observer_opaque=opaque;}
}
void lsx_pcmdsd_observe_admitted(lsx_pcmdsd *p,
    lsx_pcmdsd_admission_observer callback, void *opaque)
{
  if (p) {p->admitted=callback;p->admitted_opaque=opaque;}
}
void lsx_pcmdsd_set_clip(lsx_pcmdsd *p, int warn_and_clip)
{
  if (p) {
    /* Frozen DSD1024 controllers reject overshoot; never silently clip. */
    p->clip_overload=!!warn_and_clip && !p->profile->sdm1024;
    p->report.clip_ceiling_applied=p->clip_overload?p->clip_ceiling:0.;
  }
}
void lsx_pcmdsd_set_gain(lsx_pcmdsd *p, double attenuation)
{
  if (p && isfinite(attenuation) && attenuation>0 && attenuation<=1) {
    p->gain=attenuation;
    p->report.applied_headroom_db=-20*log10(attenuation);
  }
}
void lsx_pcmdsd_set_peak_scan(lsx_pcmdsd *p)
{ if (p) p->peak_only=1; }
static void observe(lsx_pcmdsd *p, lsx_pcmdsd_stage stage,
    const double *samples, size_t count)
{
  if (p->observer && count) p->observer(p->observer_opaque,stage,samples,count);
}

const lsx_pcmdsd_profile *lsx_pcmdsd_profile_find(uint32_t hz)
{
  size_t i;
  for (i=0;i<array_length(profiles);++i)
    if (profiles[i].native_hz==hz) return &profiles[i];
  return NULL;
}
const lsx_pcmdsd_profile *lsx_pcmdsd_profile_find_id(uint32_t hz,
    const char *id)
{
  size_t i;
  if (!id) return NULL;
  for (i=0;i<array_length(profiles);++i)
    if (profiles[i].native_hz==hz && !strcmp(profiles[i].id,id))
      return &profiles[i];
  return NULL;
}

/* The strict binary64 route has its own DSD1024 default. Keep legacy
 * rate-default lookup unchanged for the 32-bit and auto graphs. */
const lsx_pcmdsd_profile *lsx_pcmdsd_f64_profile_find(uint32_t hz)
{
  return hz==45158400u ? lsx_pcmdsd_profile_find_id(hz,lsx_dsd_encode_id_SDM1024) :
      lsx_pcmdsd_profile_find(hz);
}

/* Explicit development admission is independent of release qualification.
 * All other profiles keep their existing release gate. */
int lsx_pcmdsd_profile_selectable(const lsx_pcmdsd_profile *p)
{ return p && (p->qualified || p->development_selectable); }

int lsx_pcmdsd_qualified(uint32_t hz)
{
  const lsx_pcmdsd_profile *p=lsx_pcmdsd_profile_find(hz);
  return p && p->qualified;
}

static sox_dsd_status_t fail_stream(lsx_pcmdsd *p, lsx_pcmdsd_failure why,
    double value, unsigned coordinate)
{
  if (!p->error) {
    p->report.failure=why;
    p->report.failure_value=value;
    p->report.coordinate=coordinate;
    p->report.first_bad_frame=p->sdm.frames;
    if (why==LSX_PCMDSD_INTERPOLATION_OVERLOAD)
      p->report.minimum_attenuation_db=20.*log10(fabs(value)/.5);
    p->error=SOX_DSD_NUMERIC_ERROR;
  }
  return p->error;
}

enum { PCMDSD_UNPACED, PCMDSD_PACED, PCMDSD_LEGACY_EFFECT,
  PCMDSD_PAIR_PACED, PCMDSD_PAIR_LEGACY };

static sox_dsd_status_t create_selected(uint32_t source_hz,
    uint32_t native_hz, double scale, unsigned channel,
    const sdm_profile_t *control, const double bounds[8],
    const lsx_pcmdsd_profile *profile, unsigned workers, unsigned channels,
    unsigned paced, const lsx_pcmdsd *donor, lsx_pcmdsd **out)
{
  lsx_pcmdsd *p;
  lsx_rate_f64_config cfg;
  sox_dsd_status_t rc;
  unsigned i;
  const unsigned paired=paced==PCMDSD_PAIR_PACED || paced==PCMDSD_PAIR_LEGACY;
  if (!out) return SOX_DSD_BAD_ARGUMENT;
  *out=NULL;
  if (!source_hz || (scale!=.5 && scale!=1.)) return SOX_DSD_BAD_ARGUMENT;
  if (!profile || profile->native_hz!=native_hz) return SOX_DSD_UNSUPPORTED;
  /* No legacy SDM control or guard exists at a resonator clock. */
  if ((profile->resonator || profile->sdm12 || profile->sdm10 || profile->sdm7 || profile->sdm256_r5 || profile->sdm1024 || profile->sdm512_r15) && (control || bounds)) return SOX_DSD_UNSUPPORTED;
  if (!profile->resonator && !profile->sdm12 && !profile->sdm10 && !profile->sdm7 && !profile->sdm256_r5 && !profile->sdm1024 && !profile->sdm512_r15 && !control)
    control=sdm_profile_find(profile->id,native_hz);
  if (!profile->resonator && !profile->sdm12 && !profile->sdm10 && !profile->sdm7 && !profile->sdm256_r5 && !profile->sdm1024 && !profile->sdm512_r15 && (!control || sdm_profile_rate(control)!=native_hz))
    return SOX_DSD_UNSUPPORTED;
  /* An explicitly named candidate chooses its matching composite definition;
   * legacy diagnostic controls retain the existing per-clock default. */
  if (control) {
    const lsx_pcmdsd_profile *named=lsx_pcmdsd_profile_find_id(
        native_hz,sdm_profile_id(control));
    if (named) profile=named;
  }
  if (bounds) for (i=0;i<8;++i)
    if (!isfinite(bounds[i]) || bounds[i]<=0) return SOX_DSD_BAD_ARGUMENT;
  if (donor && (!paced || (!!donor->edge_pair!=paired) || donor->profile!=profile || donor->input_hz!=source_hz ||
      donor->scale!=scale)) return SOX_DSD_BAD_ARGUMENT;
  p=lsx_dsd_calloc(1,sizeof(*p));
  if (!p) return SOX_DSD_NUMERIC_ERROR;
  p->profile=profile;
  p->input_hz=source_hz;
  p->scale=scale;
  p->gain=1.;
  p->clip_ceiling=lsx_pcmdsd_profile_clip_ceiling(profile);
  /* Two SOURCE int32 LSBs in normalized PCM, mapped by the resolved scale. */
  p->envelope=(profile->sdm12 || profile->sdm10 || profile->sdm7 || profile->sdm256_r5 || profile->sdm1024 || profile->sdm512_r15)?.5:.5+scale*(2./SOX_SAMPLE_MAX);
  p->guarded=bounds!=NULL;
  if (bounds) memcpy(p->bounds,bounds,sizeof(p->bounds));
  p->report.channel=channel;
  p->report.first_bad_frame=UINT64_MAX;
  p->report.coordinate=UINT_MAX;
  p->report.effective_pass_hz=source_hz==profile->working_hz?profile->pass_hz:
      fmin(profile->pass_hz,.475*fmin(source_hz,profile->working_hz));
  p->fir_avx=lsx_dsd_fir_run_avx();
  p->ring=lsx_dsd_calloc(2*profile->taps,sizeof(*p->ring));
  if (!p->ring) {lsx_pcmdsd_destroy(p);return SOX_DSD_NUMERIC_ERROR;}
  if (paired) {
    p->edge_pair=lsx_dsd_calloc(1,sizeof(*p->edge_pair)+2*profile->taps*sizeof(double));
    if (!p->edge_pair) {lsx_pcmdsd_destroy(p);return SOX_DSD_NUMERIC_ERROR;}
  }
  cfg.input_hz=source_hz;
  cfg.output_hz=profile->working_hz;
  cfg.rejection_db=180.;cfg.bandwidth_0db_pct=95.;cfg.phase_percent=50;
  rc=donor?lsx_rate_f64_clone_pristine(donor->source,&p->source):
      paired?lsx_rate_f64_create_pair(&cfg,paced==PCMDSD_PAIR_PACED,&p->source):
      paced==PCMDSD_LEGACY_EFFECT?lsx_rate_f64_create_legacy_effect(&cfg,&p->source):
      paced?lsx_rate_f64_create_paced(&cfg,&p->source):
      lsx_rate_f64_create(&cfg,&p->source);
  if (rc!=SOX_DSD_OK) {lsx_pcmdsd_destroy(p);return rc;}
  cfg.input_hz=profile->working_hz;cfg.output_hz=native_hz;
  rc=donor?lsx_rate_f64_clone_pristine(donor->interpolator,&p->interpolator):
      paired?lsx_rate_f64_create_pair(&cfg,paced==PCMDSD_PAIR_PACED,&p->interpolator):
      paced==PCMDSD_LEGACY_EFFECT?lsx_rate_f64_create_legacy_effect(&cfg,&p->interpolator):
      paced?lsx_rate_f64_create_paced(&cfg,&p->interpolator):
      lsx_rate_f64_create(&cfg,&p->interpolator);
  if (rc!=SOX_DSD_OK) {lsx_pcmdsd_destroy(p);return rc;}
  if (profile->sdm1024) {
    if (lsx_sdm1024_init(&p->sdm1024)) {lsx_pcmdsd_destroy(p);return SOX_DSD_UNSUPPORTED;}
    *out=p;return SOX_DSD_OK;
  }
  if (profile->sdm512_r15) {
    if (lsx_sdm512_init(&p->sdm512)) {lsx_pcmdsd_destroy(p);return SOX_DSD_UNSUPPORTED;}
    *out=p;return SOX_DSD_OK;
  }
  if (profile->sdm256_r5) {
    if (lsx_sdm256_init(&p->sdm256)) {lsx_pcmdsd_destroy(p);return SOX_DSD_UNSUPPORTED;}
    *out=p;return SOX_DSD_OK;
  }
  if (profile->sdm10) {
    const char *id=sdm10_id(3);
    if (!id || strcmp(id,LSX_SDM10_CANDIDATE_ID) || sdm10_init(&p->sdm10,3)!=SDM10_OK) {
      lsx_pcmdsd_destroy(p);return SOX_DSD_UNSUPPORTED;
    }
    *out=p;return SOX_DSD_OK;
  }
  if (profile->sdm7) {
    unsigned lane=0, lanes=1;
#ifdef HAVE_OPENMP
    if (channels && sox_globals.use_threads) {lane=channel;lanes=channels;}
#endif
    if (lsx_sdm7_stream_create(workers,lane,lanes,&p->sdm7)) {
      lsx_pcmdsd_destroy(p);return SOX_DSD_UNSUPPORTED;
    }
    p->report.sdm7_workers_requested=workers;
    *out=p;return SOX_DSD_OK;
  }
  if (profile->sdm12) {
    const char *force=getenv("SOX_DSD_SDM12_BACKEND");
    unsigned lane=0, lanes=1;
    /* Serial channel flows never overlap: each R16 call joins its workers
     * before returning. Reuse the same physical cores for each such flow. */
#ifdef HAVE_OPENMP
    if (channels && sox_globals.use_threads) {lane=channel; lanes=channels;}
#endif
    if ((force && strcmp(force,"auto") && strcmp(force,"scalar")) ||
        lsx_sdm12_stream_create(LSX_SDM12_CONTROLLER,workers,lane,lanes,
            force && !strcmp(force,"scalar"),&p->sdm12)!=BEAM_OK) {
      lsx_pcmdsd_destroy(p);return SOX_DSD_UNSUPPORTED;
    }
    p->report.sdm12_workers_requested=workers;
    *out=p;return SOX_DSD_OK;
  }
  if (profile->resonator) {
    /* The kernel refuses a non-default rounding or MXCSR environment. */
    if (lsx_dsd_resonator_init(&p->resonator,native_hz)!=LSX_DSD_RESONATOR_OK) {
      lsx_pcmdsd_destroy(p);
      return SOX_DSD_UNSUPPORTED;
    }
    *out=p;
    return SOX_DSD_OK;
  }
  /* A forced unavailable ISA fails context creation, never execution. */
  {
    int sel=lsx_dsd_kernel_select_sdm_rate(NULL,native_hz,&p->sdm_kernel);
    if (sel) {
      lsx_pcmdsd_destroy(p);
      return sel==-2 ? SOX_DSD_UNSUPPORTED : SOX_DSD_BAD_ARGUMENT;
    }
  }
  sdm_normal_init(&p->sdm,control);
  sdm_normal_monitor_init(&p->report.monitor);
  sdm_normal_attach_monitor(&p->sdm,&p->report.monitor);
  *out=p;
  return SOX_DSD_OK;
}

sox_dsd_status_t lsx_pcmdsd_candidate_create(uint32_t source_hz,
    uint32_t native_hz,double scale,unsigned channel,const sdm_profile_t *control,
    const double bounds[8],lsx_pcmdsd **out)
{
  const lsx_pcmdsd_profile *profile=lsx_pcmdsd_profile_find(native_hz);
  if (native_hz==11289600u && (control || bounds))
    profile=lsx_pcmdsd_profile_find_id(native_hz,LSX_DSD_V1_DSD256_ID);
  if (native_hz==22579200u && (control || bounds))
    profile=lsx_pcmdsd_profile_find_id(native_hz,LSX_DSD_V2_DSD512_ID);
  return create_selected(source_hz,native_hz,scale,channel,control,bounds,profile,0,1,PCMDSD_UNPACED,NULL,out);
}

static sox_dsd_status_t create_profile(uint32_t source_hz,
    const lsx_pcmdsd_profile *profile,double scale,unsigned channel,
    unsigned channels,unsigned workers,unsigned paced,const lsx_pcmdsd *donor,lsx_pcmdsd **out)
{
  if (!out) return SOX_DSD_BAD_ARGUMENT;
  *out=NULL;
  if (!lsx_pcmdsd_profile_selectable(profile)) return SOX_DSD_UNSUPPORTED;
  return create_selected(source_hz,profile->native_hz,scale,channel,NULL,
      profile->bounds,profile,workers,channels,paced,donor,out);
}

sox_dsd_status_t lsx_pcmdsd_create_profile(uint32_t source_hz,
    const lsx_pcmdsd_profile *profile,double scale,unsigned channel,
    unsigned channels,unsigned workers,lsx_pcmdsd **out)
{
  return create_profile(source_hz,profile,scale,channel,channels,workers,PCMDSD_UNPACED,NULL,out);
}

sox_dsd_status_t lsx_pcmdsd_create_profile_paced(uint32_t source_hz,
    const lsx_pcmdsd_profile *profile,double scale,unsigned channel,
    unsigned channels,unsigned workers,lsx_pcmdsd **out)
{
  return create_profile(source_hz,profile,scale,channel,channels,workers,PCMDSD_PACED,NULL,out);
}

sox_dsd_status_t lsx_pcmdsd_create_profile_paced_sibling(uint32_t source_hz,
    const lsx_pcmdsd_profile *profile,double scale,unsigned channel,
    unsigned channels,unsigned workers,const lsx_pcmdsd *donor,lsx_pcmdsd **out)
{
  return create_profile(source_hz,profile,scale,channel,channels,workers,PCMDSD_PACED,donor,out);
}

sox_dsd_status_t lsx_pcmdsd_create_profile_pair(uint32_t source_hz,
    const lsx_pcmdsd_profile *profile,double scale,unsigned channel,
    unsigned channels,unsigned workers,unsigned exact,const lsx_pcmdsd *donor,lsx_pcmdsd **out)
{
  if (exact>1) return SOX_DSD_BAD_ARGUMENT;
  return create_profile(source_hz,profile,scale,channel,channels,workers,
      exact?PCMDSD_PAIR_PACED:PCMDSD_PAIR_LEGACY,donor,out);
}

sox_dsd_status_t lsx_pcmdsd_create(uint32_t source_hz, uint32_t native_hz,
    double scale, unsigned channel, lsx_pcmdsd **out)
{
  const lsx_pcmdsd_profile *profile=lsx_pcmdsd_profile_find(native_hz);
  if (!out) return SOX_DSD_BAD_ARGUMENT;
  *out=NULL;
  if (!profile || !profile->qualified) return SOX_DSD_UNSUPPORTED;
  return lsx_pcmdsd_candidate_create(source_hz,native_hz,scale,channel,NULL,
      profile->bounds,out);
}

/* The certified resonator path. Admission matches the legacy kernels: a
 * nonfinite sample or one beyond the envelope fails after the prefix before
 * it is modulated, and the peak covers every sample examined. The envelope
 * (0.5 plus two source LSBs) is inside the kernel's certified input bound,
 * which the kernel enforces again. */
/* A private mono publication buffer is MSB-first, at most one 512-frame
 * logical call. Append into zeroed storage; arbitrary subcall tails join
 * without inserting padding. Expanded callers retain their old symbols. */
static void emit_int8(sox_sample_t *out,uint8_t *packed,size_t at,
    const int8_t *bits,size_t n)
{
  size_t i=0;
  if (!packed) {
    for (;i<n;++i) out[at+i]=bits[i]>0?SOX_SAMPLE_MAX:-SOX_SAMPLE_MAX;
    return;
  }
  while (i<n && ((at+i)&7)) {
    packed[(at+i)/8]|=(uint8_t)((bits[i]>0)<<(7-((at+i)&7)));
    ++i;
  }
#ifdef __SSE2__
  for (;n-i>=8;i+=8)
    packed[(at+i)/8]=lsx_dsd_reverse_byte((uint8_t)_mm_movemask_epi8(_mm_cmpgt_epi8(
        _mm_loadl_epi64((const __m128i *)(const void *)(bits+i)),_mm_setzero_si128())));
#endif
  while (n-i>=8) {
    packed[(at+i)/8]=(uint8_t)((bits[i]>0)<<7 | (bits[i+1]>0)<<6 |
        (bits[i+2]>0)<<5 | (bits[i+3]>0)<<4 | (bits[i+4]>0)<<3 |
        (bits[i+5]>0)<<2 | (bits[i+6]>0)<<1 | (bits[i+7]>0));
    i+=8;
  }
  for (;i<n;++i) packed[(at+i)/8]|=(uint8_t)((bits[i]>0)<<(7-((at+i)&7)));
}

static void append_msb(uint8_t *out,size_t at,const uint8_t *bits,size_t n)
{
  size_t i;
  if (!n) return;
  if (!(at&7)) {
    memcpy(out+at/8,bits,(n+7)/8);
    if (n&7) out[(at+n)/8]&=(uint8_t)(0xffu<<(8-(n&7)));
    return;
  }
  for (i=0;i<n;++i)
    out[(at+i)/8]|=(uint8_t)(((bits[i/8]>>(7-(i&7)))&1u)<<(7-((at+i)&7)));
}

/* The two-channel kernels of dsd_sdm_lanes.h. One stream (r NULL) or two of
 * one profile, up to LSX_SDM_LANES_BLOCK samples. Returns 0 with nothing
 * changed if the reference kernels must do the block. */
static int lane_block(lsx_pcmdsd *l,lsx_pcmdsd *r,const double *a,const double *b,size_t n,uint64_t *w)
{
  const lsx_pcmdsd_profile *profile=l->profile;
  /* A maximum that is known for the whole call is reported at its end. */
  const double x=l->is_known?l->known:lsx_dsd_abs_max(a,n,0.);
  const double y=!r?0.:r->is_known?r->known:lsx_dsd_abs_max(b,n,0.);
  if (!n || !(x<=l->envelope) || !(y<=l->envelope) || n>UINT64_MAX-l->sdm.frames ||
      (r && n>UINT64_MAX-r->sdm.frames)) return 0;
  if (profile->resonator) {
    if (!lsx_dsd_resonator_block(&l->resonator,r?&r->resonator:NULL,a,b,n,w)) return 0;
  } else if (profile->sdm256_r5) {
    if (!lsx_sdm256_block(&l->sdm256,r?&r->sdm256:NULL,a,b,n,w)) return 0;
  } else if (profile->sdm1024) {
    if (!lsx_sdm1024_block(&l->sdm1024,r?&r->sdm1024:NULL,a,b,n,w)) return 0;
  } else return 0;
  l->sdm.frames+=n;if (!l->is_known && x>l->report.peak) l->report.peak=x;
  if (r) {r->sdm.frames+=n;if (!r->is_known && y>r->report.peak) r->report.peak=y;}
  return 1;
}

/* n decisions of a lane block to the storage of emit_int8. The address of
 * these loops is worth 2% of a DSD256 encode: other code must not move them. */
#if defined(__GNUC__)
__attribute__((aligned(64)))
#endif
static void emit_words(sox_sample_t *out,uint8_t *packed,size_t at,const uint64_t *w,size_t n)
{
  size_t i,k;
  if (!packed) {
    if (out) for (i=0;i<n;++i) out[at+i]=(w[i/64*2]>>(63-i%64))&1u?SOX_SAMPLE_MAX:-SOX_SAMPLE_MAX;
    return;
  }
  packed+=at/8;
  i=0;
#if defined(__GNUC__) && defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
  if (!(at&7)) for (;i+64<=n;i+=64,packed+=8,w+=2) {
    const uint64_t v=__builtin_bswap64(*w);
    memcpy(packed,&v,8);
  }
#endif
  for (;i<n;i+=64,packed+=8,w+=2) {
    const size_t bits=min(n-i,(size_t)64)+(at&7);
    uint64_t v=*w>>(at&7);
    packed[0]|=(uint8_t)(v>>56);
    for (k=1;8*k<bits && k<8;++k) packed[k]=(uint8_t)(v>>(56-8*k));
    if (bits>64) packed[8]=(uint8_t)(*w<<(8-(at&7)));
  }
}

static sox_dsd_status_t resonate(lsx_pcmdsd *p, const double *input,
    sox_sample_t *output, uint8_t *packed,size_t at,size_t n)
{
  size_t i,done=0,bad=n;
  int rc=LSX_DSD_RESONATOR_OK;
  const double top=lsx_dsd_abs_max(input,n,0.);
  if (top<=p->envelope && top<=DBL_MAX) {
    if (top>p->report.peak) p->report.peak=top;
  } else for (i=0;i<n;++i) {
    double x=input[i];
    if (!isfinite(x)) {bad=i;break;}
    if (fabs(x)>p->report.peak) p->report.peak=fabs(x);
    if (fabs(x)>p->envelope) {bad=i;break;}
  }
  if (bad>UINT64_MAX-p->sdm.frames)
    return fail_stream(p,LSX_PCMDSD_STREAM_ERROR,0,UINT_MAX);
  while (done<bad && rc==LSX_DSD_RESONATOR_OK) {
    int8_t bits[PCMDSD_NATIVE_BATCH];
    size_t m=min(bad-done,(size_t)PCMDSD_NATIVE_BATCH);
    rc=lsx_dsd_resonator_process(&p->resonator,input+done,bits,m);
    if (rc!=LSX_DSD_RESONATOR_OK) break;
    emit_int8(output,packed,at+done,bits,m);
    done+=m;p->sdm.frames+=m;
  }
  lsx_dsd_resonator_counters(&p->resonator,&p->report.recovery_entries,
      &p->report.recovery_steps);
  if (rc==LSX_DSD_RESONATOR_OK && bad==n) return SOX_DSD_OK;
  if (rc==LSX_DSD_RESONATOR_OK) {
    if (!isfinite(input[bad]))
      return fail_stream(p,LSX_PCMDSD_INPUT_NONFINITE,input[bad],UINT_MAX);
    return fail_stream(p,LSX_PCMDSD_INTERPOLATION_OVERLOAD,input[bad],UINT_MAX);
  }
  /* Unreachable under the certificate for admitted input. */
  return fail_stream(p,rc==LSX_DSD_RESONATOR_PROOF_BREACH ||
      rc==LSX_DSD_RESONATOR_STATE?LSX_PCMDSD_STATE_BOUND:LSX_PCMDSD_STREAM_ERROR,
      0,UINT_MAX);
}

/* The R9 predictor uses constant-input receding horizon, not future input.
 * Each block can therefore commit immediately with no synthetic EOF tail. */
static sox_dsd_status_t modulate_sdm10(lsx_pcmdsd *p,const double *in,
    sox_sample_t *out,uint8_t *packed,size_t at,size_t n)
{
  size_t done=0;
  while (done<n) {
    int8_t bits[PCMDSD_NATIVE_BATCH];
    size_t i,m=min(n-done,(size_t)PCMDSD_NATIVE_BATCH);
    int status;
    for (i=0;i<m;++i) {
      double x=in[done+i];
      if (!isfinite(x)) {
        fail_stream(p,LSX_PCMDSD_INPUT_NONFINITE,x,UINT_MAX);
        p->report.first_bad_frame=p->sdm.frames+i;return p->error;
      }
      if (fabs(x)>p->report.peak) p->report.peak=fabs(x);
      if (fabs(x)>p->envelope) {
        fail_stream(p,LSX_PCMDSD_INTERPOLATION_OVERLOAD,x,UINT_MAX);
        p->report.first_bad_frame=p->sdm.frames+i;return p->error;
      }
    }
    status=sdm10_process(&p->sdm10,in+done,bits,m);
    if (status!=SDM10_OK) {
      p->report.sdm10_status=status;
      return fail_stream(p,LSX_PCMDSD_SDM10_FAILURE,status,UINT_MAX);
    }
    emit_int8(out,packed,at+done,bits,m);
    p->sdm.frames=p->sdm10.samples;
    done+=m;
  }
  return SOX_DSD_OK;
}

/* Direct controller: every valid native sample commits immediately. The
 * enclosing pump discards the entire failed output call, as for other SDMs. */
static sox_dsd_status_t modulate_sdm256(lsx_pcmdsd *p,const double *in,sox_sample_t *out,uint8_t *packed,size_t at,size_t n)
{
  size_t done=0;
  if (n>UINT64_MAX-p->sdm.frames)
    return fail_stream(p,LSX_PCMDSD_STREAM_ERROR,0,UINT_MAX);
  while (done<n) {
    int8_t bits[PCMDSD_NATIVE_BATCH];
    lsx_r5_stats stats={0};
    size_t i,examined,m=min(n-done,(size_t)PCMDSD_NATIVE_BATCH);
    int status=lsx_sdm256_process(&p->sdm256,in+done,bits,m,&stats);
    p->sdm.frames=p->sdm256.state.samples;
    /* The kernel, not a pre-scan, determines the first failure and commits
     * its exact valid prefix. The pump will discard the failed output call. */
    if (status) {
      examined=(size_t)stats.samples;
      if (status!=4 && examined<m) ++examined;
      for (i=0;i<examined;++i)
        if (isfinite(in[done+i]) && fabs(in[done+i])>p->report.peak)
          p->report.peak=fabs(in[done+i]);
      p->report.sdm256_status=status;
      if (status==1 && stats.samples<m) {
        double x=in[done+(size_t)stats.samples];
        if (!isfinite(x)) return fail_stream(p,LSX_PCMDSD_INPUT_NONFINITE,x,UINT_MAX);
        if (fabs(x)>.5) return fail_stream(p,LSX_PCMDSD_INTERPOLATION_OVERLOAD,x,UINT_MAX);
      }
      return fail_stream(p,LSX_PCMDSD_SDM256_FAILURE,status,UINT_MAX);
    }
    p->report.peak=lsx_dsd_abs_max(in+done,m,p->report.peak);
    emit_int8(out,packed,at+done,bits,m);
    done+=m;
  }
  return SOX_DSD_OK;
}

/* Translate native committed-prefix telemetry to the existing stream report.
 * Rejected input is never converted to an apparently successful output bit. */
static sox_dsd_status_t sdm1024_failure(lsx_pcmdsd *p,double input)
{
  unsigned status=p->sdm1024.state.status;
  p->report.sdm1024_status=status;
  if (status==1) {
    if (!isfinite(input)) return fail_stream(p,LSX_PCMDSD_INPUT_NONFINITE,input,UINT_MAX);
    return fail_stream(p,LSX_PCMDSD_INTERPOLATION_OVERLOAD,input,UINT_MAX);
  }
  return fail_stream(p,LSX_PCMDSD_SDM1024_FAILURE,status,
      status==3?p->sdm1024.state.coord:UINT_MAX);
}
static void sdm1024_output(lsx_pcmdsd *p,const double *in,size_t stride,
    const uint8_t *bits,sox_sample_t *out,size_t n,size_t examined)
{
  size_t i;
  p->sdm.frames=p->sdm1024.state.frames;
  for (i=0;i<examined;++i) if (isfinite(in[i*stride]) && fabs(in[i*stride])>p->report.peak)
    p->report.peak=fabs(in[i*stride]);
  if (out) for (i=0;i<n;++i) out[i]=(bits[i/8]&(0x80u>>(i%8)))?SOX_SAMPLE_MAX:-SOX_SAMPLE_MAX;
}
static sox_dsd_status_t modulate_sdm1024(lsx_pcmdsd *p,const double *in,sox_sample_t *out,uint8_t *packed,size_t at,size_t n)
{
  size_t done=0;
  if (n>UINT64_MAX-p->sdm.frames) return fail_stream(p,LSX_PCMDSD_STREAM_ERROR,0,UINT_MAX);
  while (done<n) {
    uint8_t bits[(LSX_SDM1024_BATCH+7)/8];
    uint8_t *dst=packed && !((at+done)&7)?packed+(at+done)/8:bits;
    size_t m=min(n-done,(size_t)LSX_SDM1024_BATCH), k=lsx_sdm1024_process(&p->sdm1024,in+done,m,dst);
    unsigned status=p->sdm1024.state.status;
    sdm1024_output(p,in+done,1,dst,out?out+at+done:NULL,k,k+(k<m && status!=6));
    if (packed && dst==bits) append_msb(packed,at+done,bits,k);
    if (status || k!=m) return sdm1024_failure(p,k<m?in[done+k]:0.);
    done+=m;
  }
  return SOX_DSD_OK;
}

static sox_dsd_status_t modulate_reference(lsx_pcmdsd *p,const double *in,sox_sample_t *out,uint8_t *packed,size_t at,size_t n)
{
  return p->profile->sdm1024?modulate_sdm1024(p,in,out,packed,at,n):
      p->profile->sdm256_r5?modulate_sdm256(p,in,out,packed,at,n):resonate(p,in,out,packed,at,n);
}

/* Called on already scaled samples. No clamp, gain rescue, reset or fallback.
 * The guarded recurrence checks its next bank before committing a decision. */
static sox_dsd_status_t modulate(lsx_pcmdsd *p, const double *input,
    sox_sample_t *output,uint8_t *packed,size_t at,size_t n)
{
  size_t committed=0;
  unsigned coordinate=UINT_MAX;
  int rc;
  if (!p || (!input && n) || (!output && !packed && n)) return SOX_DSD_BAD_ARGUMENT;
  if (p->error) return p->error;
  /* A first pass for measured headroom performs the IDENTICAL SRC and FIR,
   * but never runs the SDM or writes decisions. Its maximum is the exact
   * post-interpolation, post-reference peak, including the finite EOF tail. */
  if (p->peak_only) {
    size_t i;
    if (n>UINT64_MAX-p->sdm.frames)
      return fail_stream(p,LSX_PCMDSD_STREAM_ERROR,0,UINT_MAX);
    for (i=0;i<n;++i) {
      if (!isfinite(input[i]))
        return fail_stream(p,LSX_PCMDSD_INPUT_NONFINITE,input[i],UINT_MAX);
      if (fabs(input[i])>p->report.peak) p->report.peak=fabs(input[i]);
    }
    p->sdm.frames+=n;
    return SOX_DSD_OK;
  }
  if (p->profile->resonator || p->profile->sdm256_r5 || p->profile->sdm1024) {
    uint64_t w[2*LSX_SDM_LANES_BLOCK/64];
    while (n) {
      const size_t m=min(n,(size_t)LSX_SDM_LANES_BLOCK);
      if (lane_block(p,NULL,input,NULL,m,w)) emit_words(output,packed,at,w,m);
      else {
        sox_dsd_status_t status=modulate_reference(p,input,output,packed,at,m);
        if (status!=SOX_DSD_OK) return status;
      }
      input+=m;at+=m;n-=m;
    }
    return SOX_DSD_OK;
  }
  if (p->profile->sdm10) return modulate_sdm10(p,input,output,packed,at,n);
  if (p->sdm12 || p->sdm7 || p->profile->sdm512_r15) return SOX_DSD_UNSUPPORTED; /* needs streaming lookahead */
  /* One immutable per-context call for the entire block. Each ISA kernel
   * owns its time recurrence, guard and monitor, not an indirect per bit. */
  if (packed) return SOX_DSD_UNSUPPORTED;
  rc=p->sdm_kernel->sdm_block(&p->sdm,input,n,output?output+at:NULL,&committed,
      p->guarded?p->bounds:NULL,&coordinate,p->envelope,&p->report.peak);
  if (!rc) return SOX_DSD_OK;
  if (rc==LSX_DSD_SDM_OVERLOAD)
    return fail_stream(p,LSX_PCMDSD_INTERPOLATION_OVERLOAD,input[committed],UINT_MAX);
  if (rc==LSX_DSD_SDM_FRAME_LIMIT)
    return fail_stream(p,LSX_PCMDSD_STREAM_ERROR,0,UINT_MAX);
  if (rc==LSX_DSD_SDM_NONFINITE && !isfinite(input[committed]))
    return fail_stream(p,LSX_PCMDSD_INPUT_NONFINITE,input[committed],UINT_MAX);
  return fail_stream(p,rc==LSX_DSD_SDM_BOUNDS?LSX_PCMDSD_STATE_BOUND:
      LSX_PCMDSD_STATE_NONFINITE,
      coordinate<8?p->sdm.state[p->sdm.bank^1][coordinate]:0,coordinate);
}

sox_dsd_status_t lsx_pcmdsd_modulate(lsx_pcmdsd *p,const double *input,
    sox_sample_t *output,size_t n)
{
  return modulate(p,input,output,NULL,0,n);
}

/* Append n words (stride 1 or, in a pair, 2) to a mirrored history. */
static void fir_history(double *ring,size_t L,size_t head,const double *x,size_t n)
{
  size_t i=n>L?n-L:0,at=(head+i)%L;
  for (;i<n;++i) {
    ring[at]=ring[at+L]=x[i];
    if (++at==L) at=0;
  }
}

/* Prefilter n working words. Returns the number of filtered words; the first
 * L/2 words of the stream only fill the centered window. */
static size_t feed_fir(lsx_pcmdsd *p,const double *x,const lsx_rate_pair *pair,size_t n)
{
  const size_t L=p->profile->taps,head=p->head;
  const size_t first=p->fir_received>=L/2?0:(size_t)min((uint64_t)n,L/2-p->fir_received);
  const size_t made=n-first;
  const double *h=p->profile->prefilter;
  double w[PCMDSD_MAX_TAPS+PCMDSD_BATCH],v[PCMDSD_MAX_TAPS+PCMDSD_BATCH];
  size_t i;
  memcpy(w,p->ring+head+1,(L-1)*sizeof(*w));
  if (pair) for (i=0;i<n;++i) w[L-1+i]=pair[i].continued;
  else if (x) memcpy(w+L-1,x,n*sizeof(*w));
  else memset(w+L-1,0,n*sizeof(*w));
  lsx_dsd_fir_run(h,L,w+first,made,p->filtered,p->fir_avx);
  fir_history(p->ring,L,head,w+L-1,n);
  if (p->edge_pair) {
    /* Both histories use the original FIR reduction and the same index. An
     * unchanged window therefore produces the exact reference word: filter
     * the reference only while the words differ. */
    double *ring=p->edge_pair->reference_ring,reference[PCMDSD_BATCH];
    const double *out=p->filtered;
    memcpy(v,ring+head+1,(L-1)*sizeof(*v));
    if (pair) for (i=0;i<n;++i) v[L-1+i]=pair[i].reference;
    else memset(v+L-1,0,n*sizeof(*v));
    if (memcmp(v,w,(L-1+n)*sizeof(*v))) {
      lsx_dsd_fir_run(h,L,v+first,made,reference,p->fir_avx);
      out=reference;
    }
    fir_history(ring,L,head,v+L-1,n);
    for (i=0;i<made;++i) {
      p->edge_pair->filtered[i].continued=p->filtered[i];
      p->edge_pair->filtered[i].reference=out[i];
    }
  }
  p->head=(head+n)%L;
  p->fir_received+=n;
  p->fir_produced+=made;
  return made;
}

/* At EOF use ceil(N*R/Fsrc) for the finite working sequence. The native
 * count remains round_half_up(N*Fnative/Fsrc), never this rounded length. */
static int ceil_working(lsx_pcmdsd *p, uint64_t *out)
{
  uint64_t n=p->report.input_frames, q=n/p->input_hz, r=n%p->input_hz;
  uint64_t R=p->profile->working_hz,tail=(r*R)/p->input_hz;
  if ((r*R)%p->input_hz) ++tail;
  if (q>UINT64_MAX/R || tail>UINT64_MAX-q*R) return 0;
  *out=q*R+tail;
  return *out<=UINT64_MAX-p->profile->taps;
}

static sox_dsd_status_t predictive_failure(lsx_pcmdsd *p,int status)
{
  if (p->profile->sdm512_r15) {
    p->sdm.frames=p->sdm512.state.samples;
    p->report.sdm512_status=status;
    p->report.sdm512_failed_depth=p->sdm512.failed_depth;
    return fail_stream(p,LSX_PCMDSD_SDM512_FAILURE,status,UINT_MAX);
  }

  if (p->sdm7) {
    sdm7_stats stats;
    lsx_sdm7_stream_state(p->sdm7,NULL,&stats);
    p->sdm.frames=stats.samples;
    p->report.sdm7_status=status;
    return fail_stream(p,LSX_PCMDSD_SDM7_FAILURE,status,UINT_MAX);
  }
  BeamState state;
  p->report.sdm12_status=status;
  if (!lsx_sdm12_stream_state(p->sdm12,&state)) p->sdm.frames=state.samples;
  return fail_stream(p,LSX_PCMDSD_SDM12_FAILURE,status,UINT_MAX);
}
static sox_dsd_status_t predictive_accept(lsx_pcmdsd *p,const double *in,size_t n)
{
  size_t j,take=n;
  uint64_t *received=p->split?&p->modulated:&p->native_received;
  const double top=lsx_dsd_abs_max(in,n,0.);
  if (top<=.5) {
    if (top>p->report.peak) p->report.peak=top;
  } else for (j=0;j<n;++j) {
    if (!isfinite(in[j])) {
      fail_stream(p,LSX_PCMDSD_INPUT_NONFINITE,in[j],UINT_MAX);
      p->report.first_bad_frame=*received+j;return p->error;
    }
    if (fabs(in[j])>p->report.peak) p->report.peak=fabs(in[j]);
    if (fabs(in[j])>.5) {
      fail_stream(p,LSX_PCMDSD_INTERPOLATION_OVERLOAD,in[j],UINT_MAX);
      p->report.first_bad_frame=*received+j;return p->error;
    }
  }
  if (p->profile->sdm512_r15) {
    int status=lsx_sdm512_push(&p->sdm512,in,n);
    if (status) return predictive_failure(p,status);
  } else {
    int status=p->sdm7?lsx_sdm7_stream_push(p->sdm7,in,&take):lsx_sdm12_stream_push(p->sdm12,in,&take);
    if (status || take!=n) return predictive_failure(p,status?status:(p->sdm7?LSX_SDM7_ARGUMENT:BEAM_INVARIANT));
  }
  *received+=n;return SOX_DSD_OK;
}

/* The front end of a split channel must not write the shared report. */
static void pump_failure(lsx_pcmdsd *p,int front,lsx_pcmdsd_failure why,double value)
{
  if (!front) fail_stream(p,why,value,UINT_MAX);
  else if (!p->front_error) {
    p->front_failure=why;p->front_value=value;p->front_error=SOX_DSD_NUMERIC_ERROR;
  }
}

static sox_dsd_status_t pump(lsx_pcmdsd *p,const void *input,size_t *input_n,
    sox_sample_t *output,size_t *output_n,int finish,double *raw_native,uint8_t *packed)
{
  size_t available=*input_n, capacity=*output_n,used=0,produced=0;
  double native[PCMDSD_NATIVE_BATCH];
  pcmdsd_edge_pair *edge=p->edge_pair;
  const double *single=input;
  const lsx_rate_pair *paired=input;
  int r15=p->profile->sdm512_r15;
  int predictive=(p->sdm12 || p->sdm7 || r15) && !p->peak_only && !raw_native;
  const int front=raw_native && p->split;
  sox_dsd_status_t *error=front?&p->front_error:&p->error;
  *input_n=*output_n=0;
  if (*error) return *error;
  if (p->done) return finish?SOX_DSD_DONE:SOX_DSD_BAD_ARGUMENT;
  if (!capacity) return SOX_DSD_NEED_OUTPUT;
  if ((!output && !raw_native && !packed) || (!input && available)) return *error=SOX_DSD_BAD_ARGUMENT;
  if (!finish && p->finishing) return *error=SOX_DSD_BAD_ARGUMENT;
  if (finish && !p->finishing) {
    if (!ceil_working(p,&p->working_limit) ||
        !lsx_dsd_count_convert(p->report.input_frames,p->input_hz,
            p->profile->native_hz,&p->native_limit)) goto stream_error;
    p->finishing=1;
  }
  while (produced<capacity) {
    uint64_t allowed,generated;
    size_t take,got;
    sox_dsd_status_t rc;
    if (finish) allowed=p->native_limit;
    else if (!lsx_dsd_count_convert(p->report.input_frames,p->input_hz,
        p->profile->native_hz,&allowed)) goto stream_error;
    generated=(predictive || raw_native)?p->native_received:p->sdm.frames;
    if (generated>allowed) goto stream_error;
    if (predictive) {
      int8_t bits[PCMDSD_NATIVE_BATCH];
      size_t n=min(capacity-produced,(size_t)PCMDSD_NATIVE_BATCH);
      int status;
      if (finish && generated==allowed) {
        status=r15?lsx_sdm512_end(&p->sdm512):p->sdm7?lsx_sdm7_stream_end(p->sdm7):lsx_sdm12_stream_end(p->sdm12,NULL);
        if (status) {predictive_failure(p,status);goto failed;}
      }
      status=r15?lsx_sdm512_read(&p->sdm512,bits,&n):p->sdm7?lsx_sdm7_stream_read(p->sdm7,bits,&n):lsx_sdm12_stream_read(p->sdm12,bits,&n);
      if (status) {predictive_failure(p,status);goto failed;}
      emit_int8(output,packed,produced,bits,n);
      produced+=n;p->sdm.frames+=n;
      if (r15?lsx_sdm512_done(&p->sdm512):p->sdm7?lsx_sdm7_stream_done(p->sdm7):lsx_sdm12_stream_done(p->sdm12)) {p->done=1;break;}
      if (n) continue;
    } else if (finish && generated==allowed) {p->done=1;break;}

    /* Prefer draining the downstream SRC before accepting more upstream
     * input. The source-derived holdback prevents premature tail commits. */
    take=p->filtered_n-p->filtered_pos;
    got=(size_t)min((uint64_t)(predictive?
        min(r15?lsx_sdm512_space(&p->sdm512):p->sdm7?lsx_sdm7_stream_space(p->sdm7):lsx_sdm12_stream_space(p->sdm12),(size_t)PCMDSD_NATIVE_BATCH):
        min(capacity-produced,(size_t)PCMDSD_NATIVE_BATCH)),allowed-generated);
    if (got) {
      if (finish && p->source_done && p->fir_produced==p->working_limit && !take) {
        rc=edge?lsx_rate_f64_finish_pair(p->interpolator,allowed,edge->native,&got):
            lsx_rate_f64_finish(p->interpolator,allowed,native,&got);
        if (rc!=SOX_DSD_NEED_OUTPUT && rc!=SOX_DSD_DONE) goto stream_error;
      } else {
        rc=edge?lsx_rate_f64_process_pair(p->interpolator,edge->filtered+p->filtered_pos,&take,edge->native,&got):
            lsx_rate_f64_process(p->interpolator,p->filtered+p->filtered_pos,
            &take,native,&got);
        if (rc!=SOX_DSD_NEED_INPUT && rc!=SOX_DSD_NEED_OUTPUT) goto stream_error;
        p->filtered_pos+=take;
      }
      if (got) {
        size_t j;
        if (edge) for (j=0;j<got;++j)
          native[j]=p->peak_only?edge->native[j].reference:edge->native[j].continued;
        observe(p,LSX_PCMDSD_STAGE_NATIVE,native,got);
        lsx_dsd_scale_run(native,got,p->scale*p->gain);
        observe(p,LSX_PCMDSD_STAGE_SCALED,native,got);
        /* A clipped interpolated overshoot is a recoverable user-level
         * amplitude condition. Keep certified SDM state/nonfinite guards
         * fail-closed. Core clients stay strict unless the CLI enables it. */
        if (p->clip_overload && !p->peak_only &&
            lsx_dsd_abs_max(native,got,0.)>p->clip_ceiling)
          for (j=0;j<got;++j) if (isfinite(native[j]) &&
              fabs(native[j])>p->clip_ceiling) {
            native[j]=copysign(p->clip_ceiling,native[j]);
            if (p->report.clipped_native_samples<UINT64_MAX)
              ++p->report.clipped_native_samples;
          }
        /* Diagnostic-only post-clip, pre-modulation words: this observer
         * sees the actual certified resonator admission input. */
        if (p->admitted) p->admitted(p->admitted_opaque,native,got);
        if (raw_native) {
          memcpy(raw_native+produced,native,got*sizeof(*native));
          produced+=got;p->native_received+=got;
        } else if (predictive) {
          if (predictive_accept(p,native,got)!=SOX_DSD_OK) goto failed;
        } else {
          if (modulate(p,native,output,packed,produced,got)!=SOX_DSD_OK) goto failed;
          produced+=got;
        }
        continue;
      }
      if (take) continue;
    }
    if (p->filtered_pos==p->filtered_n) {
      p->filtered_pos=p->filtered_n=0;
      if (p->working_pos<p->working_n) {
        size_t index=p->working_pos;
        for (;index<p->working_n;++index) {
          double x=p->working[index];
          if (!isfinite(x) || (edge && !isfinite(edge->working[index].reference))) {
            if (!front) {pump_failure(p,front,LSX_PCMDSD_INPUT_NONFINITE,x);goto failed;}
            p->poisoned=1;p->poison=x;p->working_n=index; /* what precedes it goes on */
            break;
          }
        }
        index=p->working_pos;
        p->filtered_n=feed_fir(p,p->working+index,edge?edge->working+index:NULL,p->working_n-index);
        p->working_pos=p->working_n;
        if (!p->filtered_n) continue;
      } else if (finish && p->source_done && p->fir_produced<p->working_limit) {
        /* Zeros complete the window: first the rest of its leading half. */
        const uint64_t half=p->profile->taps/2,lead=p->fir_received<half?half-p->fir_received:0;
        p->filtered_n=feed_fir(p,NULL,NULL,(size_t)min((uint64_t)PCMDSD_BATCH,
            p->working_limit-p->fir_produced+lead));
      }
      if (p->filtered_n) {
        observe(p,LSX_PCMDSD_STAGE_PREFILTER,p->filtered,p->filtered_n);
        continue;
      }
    }
    if (p->poisoned) {
      if (produced) break; /* the next call fails */
      pump_failure(p,front,LSX_PCMDSD_INPUT_NONFINITE,p->poison);goto failed;
    }
    if (p->working_pos==p->working_n && !p->source_done) {
      p->working_pos=p->working_n=0;
      got=PCMDSD_BATCH;
      if (finish) {
        rc=edge?lsx_rate_f64_finish_pair(p->source,p->working_limit,edge->working,&got):
            lsx_rate_f64_finish(p->source,p->working_limit,p->working,&got);
        if (rc!=SOX_DSD_NEED_OUTPUT && rc!=SOX_DSD_DONE) goto stream_error;
        if (rc==SOX_DSD_DONE) p->source_done=1;
      } else {
        size_t j;
        take=min(available-used,(size_t)PCMDSD_BATCH);
        if (take>UINT64_MAX-p->report.input_frames) goto stream_error;
        for (j=0;j<take;++j) {
          double v=edge?paired[used+j].continued:single[used+j];
          if (!isfinite(v) || (edge && !isfinite(paired[used+j].reference))) {
            pump_failure(p,front,LSX_PCMDSD_INPUT_NONFINITE,v);goto failed;
          }
        }
        rc=edge?lsx_rate_f64_process_pair(p->source,paired?paired+used:NULL,&take,edge->working,&got):
            lsx_rate_f64_process(p->source,single?single+used:NULL,&take,p->working,&got);
        if (rc!=SOX_DSD_NEED_INPUT && rc!=SOX_DSD_NEED_OUTPUT) goto stream_error;
        if (edge) {
          if (p->observer) {
            for (j=0;j<take;++j) p->working[j]=paired[used+j].continued;
            observe(p,LSX_PCMDSD_STAGE_SOURCE,p->working,take);
          }
        } else observe(p,LSX_PCMDSD_STAGE_SOURCE,single?single+used:NULL,take);
        used+=take;
        p->report.input_frames+=take;
      }
      if (edge) for (size_t j=0;j<got;++j) p->working[j]=edge->working[j].continued;
      p->working_n=got;
      observe(p,LSX_PCMDSD_STAGE_R,p->working,got);
      if (got || p->source_done || (!finish && used<available)) continue;
    }
    /* Every iteration must consume, produce, finish a stage, or return for
     * more source samples. A stalled finite stream is a processing error. */
    if (finish) goto stream_error;
    break;
  }
  *input_n=used;*output_n=produced;
  if (!raw_native) p->report.committed_frames+=produced;
  return p->done?SOX_DSD_DONE:(produced==capacity?SOX_DSD_NEED_OUTPUT:SOX_DSD_NEED_INPUT);
stream_error:
  pump_failure(p,front,LSX_PCMDSD_STREAM_ERROR,0);
failed:
  *input_n=used;*output_n=0; /* discard ALL output from this call */
  return *error;
}

sox_dsd_status_t lsx_pcmdsd_process(lsx_pcmdsd *p,const double *in,size_t *ni,
    sox_sample_t *out,size_t *no)
{
  if (!p || p->edge_pair) return SOX_DSD_BAD_ARGUMENT;
  if (!ni || !no) return p->error=SOX_DSD_BAD_ARGUMENT;
  return pump(p,in,ni,out,no,0,NULL,NULL);
}
sox_dsd_status_t lsx_pcmdsd_process_pair(lsx_pcmdsd *p,const lsx_rate_pair *in,
    size_t *ni,sox_sample_t *out,size_t *no)
{
  if (!p || !p->edge_pair || !ni || !no) return SOX_DSD_BAD_ARGUMENT;
  return pump(p,in,ni,out,no,0,NULL,NULL);
}
sox_dsd_status_t lsx_pcmdsd_finish(lsx_pcmdsd *p,sox_sample_t *out,size_t *no)
{
  size_t n=0;
  if (!p) return SOX_DSD_BAD_ARGUMENT;
  if (!no) return p->error=SOX_DSD_BAD_ARGUMENT;
  return pump(p,NULL,&n,out,no,1,NULL,NULL);
}
int lsx_pcmdsd_packed_supported(const lsx_pcmdsd *p)
{
  return p && !p->peak_only && (p->profile->sdm1024 || p->profile->sdm256_r5 ||
      p->profile->sdm10 || p->profile->resonator || p->profile->sdm512_r15 || p->sdm7 || p->sdm12);
}

/* Capacity is in frames, bounded to 512. Caller provides ceil(capacity/8)
 * writable bytes. No result from an erroneous call may be published. */
sox_dsd_status_t lsx_pcmdsd_pump_packed(lsx_pcmdsd *p,const double *in,
    size_t *ni,uint8_t *out,size_t *no,int finish)
{
  if (!lsx_pcmdsd_packed_supported(p) || p->edge_pair || !ni || !no || !out || *no>PCMDSD_NATIVE_BATCH)
    return SOX_DSD_BAD_ARGUMENT;
  memset(out,0,(*no+7)/8);
  return pump(p,in,ni,NULL,no,finish,NULL,out);
}

sox_dsd_status_t lsx_pcmdsd_pump_packed_pair(lsx_pcmdsd *p,const lsx_rate_pair *in,
    size_t *ni,uint8_t *out,size_t *no,int finish)
{
  if (!lsx_pcmdsd_packed_supported(p) || !p->edge_pair || !ni || !no || !out || *no>PCMDSD_NATIVE_BATCH)
    return SOX_DSD_BAD_ARGUMENT;
  memset(out,0,(*no+7)/8);
  return pump(p,in,ni,NULL,no,finish,NULL,out);
}

int lsx_pcmdsd_sdm1024_pair_supported(const lsx_pcmdsd *l,const lsx_pcmdsd *r)
{
  return l && r && l->profile->sdm1024 && l->profile==r->profile && !l->peak_only && !r->peak_only;
}
/* Modulate at most one shared block of both lanes. A failed block latches
 * both channels; l->error is then nonzero. */
static sox_dsd_status_t pair_modulate(lsx_pcmdsd *l,lsx_pcmdsd *r,const double *a,const double *b,
    size_t n,sox_sample_t *ol,sox_sample_t *orr,uint8_t *bits,size_t stride,int packed)
{
  double x[2*LSX_SDM1024_BATCH];
  size_t i=0,k;
  uint64_t w[2*LSX_SDM_LANES_BLOCK/64];
  if (!n) return SOX_DSD_OK;
  if (lane_block(l,r,a,b,n,w)) {
    memset(bits,0,(n+7)/8);memset(bits+stride,0,(n+7)/8);
    emit_words(NULL,bits,0,w,n);emit_words(NULL,bits+stride,0,w+1,n);
    emit_words(ol,NULL,0,w,n);emit_words(orr,NULL,0,w+1,n);
    return SOX_DSD_OK;
  }
#ifdef __SSE2__
  for (;i+2<=n;i+=2) {
    const __m128d u=_mm_loadu_pd(a+i),v=_mm_loadu_pd(b+i);
    _mm_storeu_pd(x+2*i,_mm_unpacklo_pd(u,v));_mm_storeu_pd(x+2*i+2,_mm_unpackhi_pd(u,v));
  }
#endif
  for (;i<n;++i) {x[2*i]=a[i];x[2*i+1]=b[i];}
  k=lsx_sdm1024_process_pair(&l->sdm1024,&r->sdm1024,x,n,bits,stride);
  if (packed && k==n && !l->sdm1024.state.status && !r->sdm1024.state.status) {
    /* The controller accepted every word of this block. */
    l->report.peak=lsx_dsd_abs_max(a,n,l->report.peak);
    r->report.peak=lsx_dsd_abs_max(b,n,r->report.peak);
    l->sdm.frames=l->sdm1024.state.frames;r->sdm.frames=r->sdm1024.state.frames;
  } else {
    sdm1024_output(l,x,2,bits,ol,k,k+(k<n && l->sdm1024.state.status && l->sdm1024.state.status!=6));
    sdm1024_output(r,x+1,2,bits+stride,orr,k,k+(k<n && r->sdm1024.state.status && r->sdm1024.state.status!=6));
  }
  if (l->sdm1024.state.status || r->sdm1024.state.status || k!=n) {
    if (l->sdm1024.state.status) sdm1024_failure(l,k<n?a[k]:0.);
    if (r->sdm1024.state.status) sdm1024_failure(r,k<n?b[k]:0.);
    if (!l->error && !r->error) fail_stream(l,LSX_PCMDSD_STREAM_ERROR,0,UINT_MAX);
    /* Both streams terminal, but only actual failing lanes report a
     * controller rejection. The successful peer retains its prefix. */
    l->error=r->error=SOX_DSD_NUMERIC_ERROR;
    return SOX_DSD_NUMERIC_ERROR;
  }
  return SOX_DSD_OK;
}
/* Both independent SRC pipelines produce the same count from the same timebase.
 * Only the shared-prefix kernel commits physical states. The coordinator never
 * publishes output from a failed call. Raw generation is bounded to one block. */
static sox_dsd_status_t pair_pump(lsx_pcmdsd *l,lsx_pcmdsd *r,
    const void *il,const void *ir,size_t *ni,sox_sample_t *ol,sox_sample_t *orr,size_t *no,int finish,uint8_t *packed)
{
  double a[LSX_SDM1024_BATCH],b[LSX_SDM1024_BATCH];
  uint8_t scratch[2*((LSX_SDM1024_BATCH+7)/8)]={0};
  uint8_t *bits=packed?packed:scratch;
  size_t nl=*ni,nr=*ni,ml=*no,mr=*no,stride=(LSX_SDM1024_BATCH+7)/8;
  sox_dsd_status_t al,ar;
  *ni=*no=0;
  if (!lsx_pcmdsd_sdm1024_pair_supported(l,r) || ml>LSX_SDM1024_BATCH) return SOX_DSD_BAD_ARGUMENT;
  l->sdm1024_paired=r->sdm1024_paired=1;
  al=pump(l,il,&nl,NULL,&ml,finish,a,NULL);
  ar=pump(r,ir,&nr,NULL,&mr,finish,b,NULL);
  if (al!=SOX_DSD_NEED_INPUT && al!=SOX_DSD_NEED_OUTPUT && al!=SOX_DSD_DONE) return al;
  if (ar!=SOX_DSD_NEED_INPUT && ar!=SOX_DSD_NEED_OUTPUT && ar!=SOX_DSD_DONE) return ar;
  if (nl!=nr || ml!=mr || al!=ar) return fail_stream(l,LSX_PCMDSD_STREAM_ERROR,0,UINT_MAX);
  if (ml && pair_modulate(l,r,a,b,ml,ol,orr,bits,stride,packed!=NULL)!=SOX_DSD_OK) return l->error;
  l->report.committed_frames+=ml;r->report.committed_frames+=ml;
  *ni=nl;*no=ml;return al;
}
sox_dsd_status_t lsx_pcmdsd_sdm1024_pair_pump(lsx_pcmdsd *l,lsx_pcmdsd *r,
    const double *il,const double *ir,size_t *ni,sox_sample_t *ol,sox_sample_t *orr,size_t *no,int finish)
{
  if (!l || !r || l->edge_pair || r->edge_pair) return SOX_DSD_BAD_ARGUMENT;
  return pair_pump(l,r,il,ir,ni,ol,orr,no,finish,NULL);
}
/* The paired reference changes only the SRC/FIR input words; both lanes
 * keep the shared-prefix stereo controller. */
sox_dsd_status_t lsx_pcmdsd_sdm1024_pair_pump_pair(lsx_pcmdsd *l,lsx_pcmdsd *r,
    const lsx_rate_pair *il,const lsx_rate_pair *ir,size_t *ni,sox_sample_t *ol,sox_sample_t *orr,size_t *no,int finish)
{
  if (!l || !r || !l->edge_pair || !r->edge_pair) return SOX_DSD_BAD_ARGUMENT;
  return pair_pump(l,r,il,ir,ni,ol,orr,no,finish,NULL);
}

sox_dsd_status_t lsx_pcmdsd_sdm1024_pair_pump_packed(lsx_pcmdsd *l,lsx_pcmdsd *r,
    const double *il,const double *ir,size_t *ni,uint8_t *bits,size_t *no,int finish)
{
  if (!bits || !ni || !no || !l || !r || l->edge_pair || r->edge_pair) return SOX_DSD_BAD_ARGUMENT;
  return pair_pump(l,r,il,ir,ni,NULL,NULL,no,finish,bits);
}
sox_dsd_status_t lsx_pcmdsd_sdm1024_pair_pump_packed_pair(lsx_pcmdsd *l,lsx_pcmdsd *r,
    const lsx_rate_pair *il,const lsx_rate_pair *ir,size_t *ni,uint8_t *bits,size_t *no,int finish)
{
  if (!bits || !ni || !no || !l || !r || !l->edge_pair || !r->edge_pair) return SOX_DSD_BAD_ARGUMENT;
  return pair_pump(l,r,il,ir,ni,NULL,NULL,no,finish,bits);
}

sox_dsd_status_t lsx_pcmdsd_sdm1024_state_get(const lsx_pcmdsd *p,lsx_sdm1024_state *s)
{
  if (!p || !s || !p->profile->sdm1024) return SOX_DSD_BAD_ARGUMENT;
  *s=p->sdm1024.state;return SOX_DSD_OK;
}
sox_dsd_status_t lsx_pcmdsd_report_get(const lsx_pcmdsd *p,lsx_pcmdsd_report *r)
{
  if (!p || !r) return SOX_DSD_BAD_ARGUMENT;
  *r=p->report;
  if (p->profile->sdm1024 && !p->peak_only) {
    const lsx_sdm1024_state *s=&p->sdm1024.state;
    r->monitor.frames=s->frames;
    r->monitor.windows28=s->frames>=28?s->frames-27:0;
    r->monitor.excursions28=s->excursions;
    r->monitor.min_ones28=s->minpop;r->monitor.max_ones28=s->maxpop;
    r->monitor.longest_run=s->maxrun;
    memcpy(r->monitor.max_abs_state,s->peak,sizeof s->peak);
    r->monitor.overloads=r->failure==LSX_PCMDSD_INTERPOLATION_OVERLOAD;
    r->monitor.nonfinite=r->failure==LSX_PCMDSD_INPUT_NONFINITE;
    if (r->monitor.overloads) r->monitor.first_overload_frame=r->first_bad_frame;
  }
  if (p->profile->sdm10) r->sdm10_guard_interventions=p->sdm10.interventions;
  if (p->sdm7) lsx_sdm7_stream_workers(p->sdm7,&r->sdm7_workers_min,
      &r->sdm7_workers_max,&r->sdm7_worker_calls);
  if (p->sdm12) lsx_sdm12_stream_workers(p->sdm12,&r->sdm12_workers_min,
      &r->sdm12_workers_max,&r->sdm12_worker_calls);
  return SOX_DSD_OK;
}
sox_dsd_status_t lsx_pcmdsd_state_get(const lsx_pcmdsd *p,sdm_normal_t *s)
{
  if (!p || !s) return SOX_DSD_BAD_ARGUMENT;
  *s=p->sdm;s->profile=NULL;s->monitor=NULL;return SOX_DSD_OK;
}
sox_dsd_status_t lsx_pcmdsd_r5_state_get(const lsx_pcmdsd *p,lsx_r5_state *s)
{
  if (!p || !s || !p->profile->sdm256_r5) return SOX_DSD_BAD_ARGUMENT;
  *s=p->sdm256.state;return SOX_DSD_OK;
}
size_t lsx_pcmdsd_admissible(const lsx_pcmdsd *p,const double *x,size_t n)
{
  size_t i;
  if (lsx_dsd_abs_max(x,n,0.)<=p->envelope) return n;
  for (i=0;i<n;++i) if (!(fabs(x[i])<=p->envelope)) break;
  return i;
}
double lsx_pcmdsd_input_limit(const lsx_pcmdsd *p) {return p->envelope;}
void lsx_pcmdsd_refuse(lsx_pcmdsd *p,double value)
{
  const int finite=isfinite(value)!=0;
  if (p->error) return;
  if (finite && fabs(value)>p->report.peak) p->report.peak=fabs(value);
  if (p->profile->sdm256_r5) p->report.sdm256_status=1;
  if (p->profile->sdm1024) p->report.sdm1024_status=1;
  fail_stream(p,finite?LSX_PCMDSD_INTERPOLATION_OVERLOAD:LSX_PCMDSD_INPUT_NONFINITE,value,UINT_MAX);
  p->report.first_bad_frame=p->split?p->modulated:max(p->native_received,p->sdm.frames);
}
uint64_t lsx_pcmdsd_clips(const lsx_pcmdsd *p,const double *x,size_t n)
{
  uint64_t k=0;
  size_t i;
  if (p->clip_overload) for (i=0;i<n;++i) k+=fabs(x[i])==p->clip_ceiling;
  return k;
}
uint64_t lsx_pcmdsd_clipped(const lsx_pcmdsd *p) {return p->report.clipped_native_samples;}
void lsx_pcmdsd_rewind(lsx_pcmdsd *p,uint64_t source_frames,uint64_t clipped)
{
  p->report.input_frames=source_frames;
  p->report.clipped_native_samples=clipped;
}
int lsx_pcmdsd_front_ends(const lsx_pcmdsd *p) {return p->poisoned || p->front_error;}
/* Split operation. Call before the first input frame; every later call for
 * this channel must use the two halves below. A diagnostic observer keeps
 * the channel serial. commit 0 only asks. */
int lsx_pcmdsd_split(lsx_pcmdsd *p,int commit)
{
  if (!p || p->error || p->split || p->peak_only || p->observer || p->admitted ||
      p->report.input_frames || p->sdm.frames ||
      !lsx_pcmdsd_f64_profile_supported(p->profile)) return 0;
  p->split=!!commit;
  if (commit && !lsx_pcmdsd_low_query(p,&p->low)) memset(&p->low,0,sizeof(p->low));
  return 1;
}
void lsx_pcmdsd_concurrent(lsx_pcmdsd *p,unsigned lane,unsigned lanes)
{
  if (p->sdm7) lsx_sdm7_stream_cores(p->sdm7,lane,lanes);
}
/* Source words to scaled, clipped native words: input is double or, for a
 * paired channel, lsx_rate_pair. The same scheduler as the serial pump. */
sox_dsd_status_t lsx_pcmdsd_front(lsx_pcmdsd *p,const void *in,size_t *ni,
    double *native,size_t *no,int finish)
{
  if (!p || !p->split || !ni || !no || !native) return SOX_DSD_BAD_ARGUMENT;
  return pump(p,in,ni,NULL,no,finish,native,NULL);
}
int lsx_pcmdsd_low_query(const lsx_pcmdsd *p,lsx_rate_f64_blocks *b)
{
  return p && !p->edge_pair && !p->peak_only && lsx_rate_f64_blocks_query(p->interpolator,b);
}
/* Working-rate words through the prefilter into the interpolator. */
static int low_feed(lsx_pcmdsd *p,const double *x,size_t n)
{
  size_t i,made;
  if (x) for (i=0;i<n;++i) if (!isfinite(x[i])) {
    p->poisoned=1;p->poison=x[i];n=i;break;
  }
  made=feed_fir(p,x,NULL,n);
  if (lsx_rate_f64_feed(p->interpolator,p->filtered,made)!=SOX_DSD_OK) {
    pump_failure(p,1,LSX_PCMDSD_STREAM_ERROR,0);return 0;
  }
  return 1;
}
sox_dsd_status_t lsx_pcmdsd_low(lsx_pcmdsd *p,const double *in,size_t *n,int finish,
    size_t max,double *low,size_t *blocks)
{
  const size_t offered=*n;
  size_t used=0,ready=lsx_rate_f64_blocks_ready(p->interpolator);
  const lsx_rate_f64_blocks b=p->low;
  int more=1;  /* the source SRC may have more output than one call takes */
  *n=*blocks=0;
  if (p->front_error) return p->front_error;
  if (!p->split || !p->low.kept || (!in && offered)) return SOX_DSD_BAD_ARGUMENT;
  while (ready<max && (used<offered || (more && !p->finishing)) && !p->poisoned) {
    size_t i,take=min(offered-used,(size_t)PCMDSD_BATCH),got=PCMDSD_BATCH;
    sox_dsd_status_t rc;
    if (take>UINT64_MAX-p->report.input_frames) goto stream_error;
    for (i=0;i<take;++i) if (!isfinite(in[used+i])) goto stream_error; /* the encoder checked */
    rc=lsx_rate_f64_process(p->source,in+used,&take,p->working,&got);
    if (rc!=SOX_DSD_NEED_INPUT && rc!=SOX_DSD_NEED_OUTPUT) goto stream_error;
    if (!take && !got) {
      if (used==offered) break;
      goto stream_error;
    }
    more=got==PCMDSD_BATCH;
    used+=take;p->report.input_frames+=take;
    if (got && !low_feed(p,p->working,got)) return p->front_error;
    ready=lsx_rate_f64_blocks_ready(p->interpolator);
  }
  if (finish && used==offered && !p->poisoned) {
    if (!p->finishing) {
      if (!ceil_working(p,&p->working_limit) ||
          !lsx_dsd_count_convert(p->report.input_frames,p->input_hz,
              p->profile->native_hz,&p->native_limit)) goto stream_error;
      p->finishing=1;
    }
    while (ready<max && ready*b.kept<p->native_limit-p->native_received && !p->poisoned) {
      if (!p->source_done) {
        size_t got=PCMDSD_BATCH;
        const sox_dsd_status_t rc=lsx_rate_f64_finish(p->source,p->working_limit,p->working,&got);
        if (rc!=SOX_DSD_NEED_OUTPUT && rc!=SOX_DSD_DONE) goto stream_error;
        if (rc==SOX_DSD_DONE) p->source_done=1;
        if (got && !low_feed(p,p->working,got)) return p->front_error;
      } else if (p->fir_produced<p->working_limit) {
        /* as in pump: zeros complete the prefilter's window */
        const uint64_t half=p->profile->taps/2,lead=p->fir_received<half?half-p->fir_received:0;
        if (!low_feed(p,NULL,(size_t)min((uint64_t)PCMDSD_BATCH,p->working_limit-p->fir_produced+lead)))
          return p->front_error;
      } else if (lsx_rate_f64_feed(p->interpolator,NULL,128)!=SOX_DSD_OK) goto stream_error;
      ready=lsx_rate_f64_blocks_ready(p->interpolator);
    }
    if (ready*b.kept>=p->native_limit-p->native_received)
      ready=(size_t)((p->native_limit-p->native_received+b.kept-1)/b.kept);
  }
  *n=used;*blocks=min(ready,max);
  if (*blocks) lsx_rate_f64_blocks_take(p->interpolator,*blocks,low);
  else if (p->poisoned) {
    pump_failure(p,1,LSX_PCMDSD_INPUT_NONFINITE,p->poison);return p->front_error;
  }
  return p->finishing && *blocks*b.kept>=p->native_limit-p->native_received?SOX_DSD_DONE:SOX_DSD_NEED_INPUT;
stream_error:
  pump_failure(p,1,LSX_PCMDSD_STREAM_ERROR,0);
  return p->front_error;
}
size_t lsx_pcmdsd_low_words(lsx_pcmdsd *p,size_t words)
{
  if (p->finishing) words=(size_t)min((uint64_t)words,p->native_limit-p->native_received);
  p->native_received+=words;
  return words;
}
uint64_t lsx_pcmdsd_shape(const lsx_pcmdsd *p,const double *low,size_t blocks,size_t n,
    double *native,double *scratch,double *most)
{
  uint64_t clipped=0;
  size_t i;
  const double top=lsx_rate_f64_blocks_run(p->interpolator,low,blocks,p->scale*p->gain,native,scratch);
  if (p->clip_overload && top>p->clip_ceiling)
    for (i=0;i<n;++i) if (isfinite(native[i]) && fabs(native[i])>p->clip_ceiling) {
      native[i]=copysign(p->clip_ceiling,native[i]);++clipped;
    }
  *most=n<blocks*p->low.kept || !(top<=DBL_MAX)?INFINITY:clipped?p->clip_ceiling:top;
  return clipped;
}
void lsx_pcmdsd_shaped(lsx_pcmdsd *p,uint64_t clipped)
{
  p->report.clipped_native_samples+=min(clipped,UINT64_MAX-p->report.clipped_native_samples);
}
/* Report a front-end failure once no thread uses the channel. */
sox_dsd_status_t lsx_pcmdsd_front_settle(lsx_pcmdsd *p)
{
  if (!p->front_error || p->error) return p->error;
  if (p->front_failure==LSX_PCMDSD_NO_ERROR) return p->error=p->front_error;
  fail_stream(p,p->front_failure,p->front_value,UINT_MAX);
  p->report.first_bad_frame=p->modulated; /* the frames before it are done */
  return p->error;
}
/* Largest number of decisions that a modulator can hold back. */
size_t lsx_pcmdsd_back_pending(const lsx_pcmdsd *p)
{
  return p->sdm7?2*(size_t)LSX_SDM7_BLOCK+LSX_SDM7_LOOKAHEAD:
      p->sdm12?2*(size_t)LSX_SDM12_BLOCK+LSX_SDM12_LOOKAHEAD:
      p->profile->sdm512_r15?2*(size_t)LSX_SDM512_BLOCK:0;
}
/* One lookahead modulator from position *at of n native words, with *made
 * decisions already stored. */
static sox_dsd_status_t predictive_back(lsx_pcmdsd *p,const double *native,size_t n,
    int last,uint8_t *packed,size_t *at,size_t *made)
{
  const int r15=p->profile->sdm512_r15;
  for (;;) {
    int8_t bits[PCMDSD_NATIVE_BATCH];
    size_t got=PCMDSD_NATIVE_BATCH;
    int status;
    if (last && *at==n) {
      status=r15?lsx_sdm512_end(&p->sdm512):p->sdm7?lsx_sdm7_stream_end(p->sdm7):lsx_sdm12_stream_end(p->sdm12,NULL);
      if (status) return predictive_failure(p,status);
    }
    status=r15?lsx_sdm512_read(&p->sdm512,bits,&got):p->sdm7?lsx_sdm7_stream_read(p->sdm7,bits,&got):lsx_sdm12_stream_read(p->sdm12,bits,&got);
    if (status) return predictive_failure(p,status);
    emit_int8(NULL,packed,*made,bits,got);
    *made+=got;p->sdm.frames+=got;
    if (got) continue;
    if (*at==n) break;
    got=r15?lsx_sdm512_space(&p->sdm512):p->sdm7?lsx_sdm7_stream_space(p->sdm7):lsx_sdm12_stream_space(p->sdm12);
    got=min(got,n-*at);
    if (!got) return fail_stream(p,LSX_PCMDSD_STREAM_ERROR,0,UINT_MAX);
    if (predictive_accept(p,native+*at,got)!=SOX_DSD_OK) return p->error;
    *at+=got;
  }
  if (last && (r15?!lsx_sdm512_done(&p->sdm512):p->sdm7?!lsx_sdm7_stream_done(p->sdm7):
      p->sdm12?!lsx_sdm12_stream_done(p->sdm12):0))
    return fail_stream(p,LSX_PCMDSD_STREAM_ERROR,0,UINT_MAX);
  return SOX_DSD_OK;
}
/* top: the largest magnitude of the words of the next lsx_pcmdsd_back or
 * lsx_pcmdsd_back_pair call, so that it need not look; infinite: unknown. */
void lsx_pcmdsd_back_known(lsx_pcmdsd *p,double top)
{
  p->known=top;p->is_known=top<=p->envelope;
}
/* Count a known maximum into the report: after a failure, only what the n
 * words before it hold. */
static void settle_known(lsx_pcmdsd *p,const double *native,uint64_t n)
{
  if (!p->is_known) return;
  p->is_known=0;
  p->report.peak=p->error?lsx_dsd_abs_max(native,(size_t)n,p->report.peak):max(p->report.peak,p->known);
}
/* Modulate n native words into zeroed MSB-first storage for at least
 * n + lsx_pcmdsd_back_pending() decisions. last ends the stream. */
sox_dsd_status_t lsx_pcmdsd_back(lsx_pcmdsd *p,const double *native,size_t n,
    int last,uint8_t *packed,size_t *made)
{
  size_t at=0,produced=0;
  const uint64_t frames=p->sdm.frames;
  sox_dsd_status_t rc;
  *made=0;
  if (!p->split) return SOX_DSD_BAD_ARGUMENT;
  if (p->error) return p->error;
  if (!p->sdm12 && !p->sdm7 && !p->profile->sdm512_r15) {
    rc=modulate(p,native,NULL,packed,0,n);
    settle_known(p,native,p->sdm.frames-frames);
    p->modulated+=n;produced=n;
  } else rc=predictive_back(p,native,n,last,packed,&at,&produced);
  if (rc!=SOX_DSD_OK) return rc;
  p->report.committed_frames+=produced;
  *made=produced;
  return SOX_DSD_OK;
}
/* 1 if one task should modulate both channels: the DSD1024 stereo controller
 * always does, the others if their kernel handles two channels at a time. */
int lsx_pcmdsd_back_pair_supported(const lsx_pcmdsd *l,const lsx_pcmdsd *r)
{
  if (!l || !r || l->profile!=r->profile || l->peak_only || r->peak_only) return 0;
  return l->profile->sdm1024 ||
      (l->profile->resonator && l->resonator.lanes && r->resonator.lanes) ||
      (l->profile->sdm256_r5 && l->sdm256.lanes && r->sdm256.lanes) ||
      (l->profile->sdm512_r15 && l->sdm512.lanes && r->sdm512.lanes);
}
/* Whether one stream alone has a kernel that is faster than a pair's. */
int lsx_pcmdsd_back_single(const lsx_pcmdsd *p)
{
  return (p->profile->resonator && p->resonator.mono) || (p->profile->sdm1024 && p->sdm1024.alone);
}
/* 1 if two channels cost the pair kernel no more than one. */
int lsx_pcmdsd_back_pair_free(const lsx_pcmdsd *p) {return !p->profile->sdm512_r15;}
/* Two R15 streams that hold the same number of words, block by block. Stops
 * where the streams part; the caller finishes each one by itself. */
static void r15_back_pair(lsx_pcmdsd *l,lsx_pcmdsd *r,const double *a,const double *b,
    size_t n,uint8_t *packed,size_t stride,size_t *at,size_t *made)
{
  while (!l->error && !r->error) {
    int8_t bits[LSX_SDM512_BLOCK];
    size_t nl=sizeof(bits),nr=sizeof(bits),space;
    double x,y;
    if (l->sdm512.output_n-l->sdm512.output_pos!=r->sdm512.output_n-r->sdm512.output_pos) return;
    if (lsx_sdm512_read(&l->sdm512,bits,&nl)) return;
    emit_int8(NULL,packed,*made,bits,nl);
    if (lsx_sdm512_read(&r->sdm512,bits,&nr)) return; /* cannot fail after the first */
    emit_int8(NULL,packed+stride,*made,bits,nr);
    *made+=nl;l->sdm.frames+=nl;r->sdm.frames+=nr;
    space=lsx_sdm512_space(&l->sdm512);
    if (!space || space!=lsx_sdm512_space(&r->sdm512) || n-*at<space) return;
    x=lsx_dsd_abs_max(a+*at,space,0.);y=lsx_dsd_abs_max(b+*at,space,0.);
    if (!(x<=.5) || !(y<=.5)) return;
    if (x>l->report.peak) l->report.peak=x;
    if (y>r->report.peak) r->report.peak=y;
    lsx_sdm512_push_pair(&l->sdm512,&r->sdm512,a+*at,b+*at,space);
    *at+=space;
    if (l->sdm512.status) predictive_failure(l,l->sdm512.status);
    else l->modulated+=space;
    if (r->sdm512.status) predictive_failure(r,r->sdm512.status);
    else r->modulated+=space;
  }
}
/* lsx_pcmdsd_back for two channels of one job, planes stride bytes apart.
 * Every result except DSD1024's is that of two single calls; the DSD1024
 * controller stops both channels at the first rejected frame, as pair_pump. */
void lsx_pcmdsd_back_pair(lsx_pcmdsd *l,lsx_pcmdsd *r,const double *a,const double *b,
    size_t n,int last,uint8_t *packed,size_t stride,size_t made[2],sox_dsd_status_t status[2])
{
  size_t at=0,ml=0,mr=0;
  const uint64_t fl=l->sdm.frames,fr=r->sdm.frames;
  made[0]=made[1]=0;
  status[0]=l->error;status[1]=r->error;
  if (!l->split || !r->split) {status[0]=status[1]=SOX_DSD_BAD_ARGUMENT;return;}
  if (l->profile->sdm1024) {
    if (l->error || r->error) return;
    l->sdm1024_paired=r->sdm1024_paired=1;
    for (;at<n;at+=min(n-at,(size_t)LSX_SDM1024_BATCH))
      /* a multiple of eight except in the last step */
      if (pair_modulate(l,r,a+at,b+at,min(n-at,(size_t)LSX_SDM1024_BATCH),NULL,NULL,packed+at/8,stride,1)!=SOX_DSD_OK) {
        settle_known(l,a,l->sdm.frames-fl);settle_known(r,b,r->sdm.frames-fr);
        status[0]=status[1]=l->error;return;
      }
    ml=mr=n;
  } else if (l->profile->sdm512_r15) {
    size_t atr;
    l->is_known=r->is_known=0;
    if (!l->error && !r->error) r15_back_pair(l,r,a,b,n,packed,stride,&at,&ml);
    atr=at;mr=ml;
    if (!l->error) predictive_back(l,a,n,last,packed,&at,&ml);
    if (!r->error) predictive_back(r,b,n,last,packed+stride,&atr,&mr);
  } else {
    uint64_t w[2*LSX_SDM_LANES_BLOCK/64];
    for (;at<n;at+=min(n-at,(size_t)LSX_SDM_LANES_BLOCK)) {
      const size_t m=min(n-at,(size_t)LSX_SDM_LANES_BLOCK);
      if (!l->error && !r->error && lane_block(l,r,a+at,b+at,m,w)) {
        emit_words(NULL,packed,at,w,m);emit_words(NULL,packed+stride,at,w+1,m);
        continue;
      }
      if (!l->error) modulate(l,a+at,NULL,packed,at,m);
      if (!r->error) modulate(r,b+at,NULL,packed+stride,at,m);
    }
    ml=mr=n;
  }
  settle_known(l,a,l->sdm.frames-fl);settle_known(r,b,r->sdm.frames-fr);
  status[0]=l->error;status[1]=r->error;
  if (!l->profile->sdm512_r15) {l->modulated+=n;r->modulated+=n;}
  if (!l->error) {l->report.committed_frames+=ml;made[0]=ml;}
  if (!r->error) {r->report.committed_frames+=mr;made[1]=mr;}
}

/* The ordinary native-precision coordinator serializes complete lane
 * calls. Legacy effect flows and the threaded coordinator do not
 * enter this ownership transfer. */
void lsx_pcmdsd_serial_handoff(lsx_pcmdsd *next,lsx_pcmdsd *previous)
{
  if (next && previous && next->sdm7 && previous->sdm7)
    lsx_sdm7_stream_handoff(next->sdm7,previous->sdm7);
}

void lsx_pcmdsd_destroy(lsx_pcmdsd *p)
{
  if (!p) return;
  lsx_rate_f64_destroy(p->source);
  lsx_rate_f64_destroy(p->interpolator);
  lsx_sdm12_stream_destroy(p->sdm12);
  lsx_sdm7_stream_destroy(p->sdm7);
  lsx_dsd_free(p->edge_pair);lsx_dsd_free(p->ring);lsx_dsd_free(p);
}

/* A 24-hour source duration bounds the non-exact legacy SRC clock's
 * accumulated surplus without changing its arithmetic. Standard 44.1/48
 * kHz families (integer rates related by powers of two) and known-length
 * input do not have this policy limit. The uint32 clock times 86400 fits
 * in uint64, including UINT32_MAX. */
#define LEGACY_UNKNOWN_SECONDS UINT64_C(86400)
static int legacy_standard_family(uint32_t hz)
{
  while (!(hz & 1u)) hz >>= 1;
  /* 44100 = 11025*4; 48000 = 375*128. */
  return hz==11025 || hz==375;
}
static int pair_mode(const lsx_pcmdsd_private *p);
static int effect_start(sox_effect_t *e,int candidate)
{
  lsx_pcmdsd_private *p=e->priv;
  const lsx_pcmdsd_profile *profile;
  uint32_t source;
  double scale;
  sox_dsd_status_t rc;
  if (!lsx_dsd_integer_rate(e->in_signal.rate,&source)) {
    lsx_fail("pcmdsd: positive integer source Hz required; insert an explicit rate effect");
    return SOX_EOF;
  }
  profile=lsx_pcmdsd_profile_find_id(p->options.rate_hz,
      lsx_dsd_encode_id(p->options.encode,p->options.rate_hz));
  if (!profile ||
      (p->options.pinned_native_hz && p->options.pinned_native_hz!=p->options.rate_hz)) {
    char rates[128];
    lsx_fail("pcmdsd: %s supports %s; no matching composite at %u Hz",
        lsx_dsd_encode_name(p->options.encode),lsx_dsd_encode_rates(p->options.encode,rates,sizeof(rates)),p->options.rate_hz);
    return SOX_EOF;
  }
  if (profile->sdm1024) {
    lsx_fail("pcmdsd: selected DSD1024 controller requires --precision 64");
    return SOX_EOF;
  }
  scale=p->options.reference==LSX_DSD_REF_PCM?.5:
      p->options.reference==LSX_DSD_REF_DSD?1.:
      p->resolved_reference?p->resolved_reference:.5;
  p->resolved_reference=scale;
  p->legacy_frame_limit=0;
  if (!candidate && (e->in_signal.length==SOX_UNKNOWN_LEN ||
      e->in_signal.length==SOX_UNSPEC) && !legacy_standard_family(source))
    p->legacy_frame_limit=LEGACY_UNKNOWN_SECONDS*source;
  if (candidate && !profile->sdm12 && !profile->sdm7 && !profile->sdm256_r5 && !profile->sdm1024 && !profile->sdm512_r15)
    rc=lsx_pcmdsd_candidate_create(source,profile->native_hz,scale,(unsigned)e->flow,
        NULL,profile->bounds,&p->encoder);
  else {
    /* The effects scheduler starts flows in order, before any processing.
     * Share only the immutable banks; each flow owns its history and FIFO. */
    const lsx_pcmdsd *donor=NULL;
    if (!candidate && e->flow) {
      const lsx_pcmdsd_private *first=(e-e->flow)->priv;
      donor=first->encoder;
    }
    rc=create_profile(source,profile,scale,(unsigned)e->flow,(unsigned)e->flows,
        profile->sdm7?p->options.sdm7_workers:p->options.sdm12_workers,
        candidate?PCMDSD_UNPACED:pair_mode(p)?PCMDSD_PAIR_LEGACY:PCMDSD_LEGACY_EFFECT,donor,&p->encoder);
  }
  if (rc!=SOX_DSD_OK) {
    lsx_fail("pcmdsd: %s unqualified or unavailable (status %d); no output master produced",
        profile->id,(int)rc);
    return SOX_EOF;
  }
  p->applied_gain=p->options.headroom==LSX_DSD_HEADROOM_FIXED?
      dsd_coremath_gain_from_db(-p->options.headroom_db):
      !candidate && p->options.headroom==LSX_DSD_HEADROOM_NONE &&
      p->options.clip==LSX_DSD_CLIP_WARN?
      lsx_pcmdsd_profile_clip_ceiling(profile)/.5:1.;
  if (p->options.headroom==LSX_DSD_HEADROOM_AUTO && !candidate) {
    p->scan_file=lsx_tmpfile();
    if (!p->scan_file) {
      lsx_fail("pcmdsd: cannot create headroom scan file: %s",strerror(errno));
      lsx_pcmdsd_destroy(p->encoder);p->encoder=NULL;
      return SOX_EOF;
    }
    lsx_pcmdsd_set_peak_scan(p->encoder);
  } else {
    lsx_pcmdsd_set_gain(p->encoder,p->applied_gain);
    /* Candidate/test-only controls stay strict by default. */
    lsx_pcmdsd_set_clip(p->encoder,!candidate && p->options.clip==LSX_DSD_CLIP_WARN);
  }
  e->out_signal.rate=profile->native_hz;e->out_signal.precision=1;
  /* Never let generic precision-1 gain/dither alter the native decisions. */
  e->out_signal.mult=NULL;
  return SOX_SUCCESS;
}
int lsx_pcmdsd_start(sox_effect_t *e) {return effect_start(e,0);}
int lsx_pcmdsd_candidate_start(sox_effect_t *e) {return effect_start(e,1);}
void lsx_pcmdsd_set_reference(sox_effect_t *e,double scale)
{
  if (e && !strcmp(e->handler.name,"pcmdsd"))
    ((lsx_pcmdsd_private *)e->priv)->resolved_reference=scale;
}
static int effect_failure(sox_effect_t *e)
{
  lsx_pcmdsd_private *p=e->priv;
  lsx_pcmdsd_report r={0};
  lsx_pcmdsd_report_get(p->encoder,&r);
  static const char *const failures[]={"none","nonfinite input",
    "interpolation overload","nonfinite modulator state","state guard exceeded",
    "stream error","SDM-12 encoder failure","SDM-10 encoder failure","SDM-7 encoder failure","R5 DSD256 encoder failure","DSD1024 SDM-8 encoder failure","R15 DSD512 encoder failure"};
  /* No allocation, buffer or formatting work on the successful read path.
   * The FIRST rejected sample supplies a lower bound, not the attenuation
   * that would admit the rest of the stream.  Keep that distinction visible. */
  if (r.failure==LSX_PCMDSD_SDM512_FAILURE) {
    lsx_fail("pcmdsd: R15 DSD512 %s (status %d, depth %u) at native frame %" PRIu64
        ", channel %u; output block discarded",lsx_sdm512_status_reason(r.sdm512_status),
        r.sdm512_status,r.sdm512_failed_depth,r.first_bad_frame,r.channel);
  } else if (r.failure==LSX_PCMDSD_SDM256_FAILURE) {
    lsx_fail("pcmdsd: R5 DSD256 %s (status %d) at native frame %" PRIu64
        ", channel %u; output block discarded",lsx_sdm256_status_reason(r.sdm256_status),
        r.sdm256_status,r.first_bad_frame,r.channel);
  } else if (r.failure==LSX_PCMDSD_SDM7_FAILURE) {
    lsx_fail("pcmdsd: SDM-7 %s (status %d) at native frame %" PRIu64
        ", channel %u; output block discarded",lsx_sdm7_status_reason(r.sdm7_status),
        r.sdm7_status,r.first_bad_frame,r.channel);
  } else if (r.failure==LSX_PCMDSD_SDM12_FAILURE) {
    static const char *const reasons[]={"ok","argument","floating-point environment",
      "input domain","state","search exhaustion","invariant breach"};
    unsigned status=(unsigned)r.sdm12_status;
    lsx_fail("pcmdsd: SDM-12 %s (R16 status %u) at native frame %" PRIu64
        ", channel %u; output block discarded",status<array_length(reasons)?reasons[status]:"unknown failure",
        status,r.first_bad_frame,r.channel);
  } else if (r.failure==LSX_PCMDSD_INTERPOLATION_OVERLOAD) {
    lsx_fail("pcmdsd: %s (failure %u) at native frame %" PRIu64
        ", channel %u, coordinate %u, value %.17g, observed peak %.17g; "
        "minimum explicit attenuation %.9g dB (lower bound from first "
        "overloaded sample; later peaks may require more); output block discarded",
        failures[r.failure],(unsigned)r.failure,r.first_bad_frame,r.channel,
        r.coordinate,r.failure_value,r.peak,r.minimum_attenuation_db);
  } else {
    lsx_fail("pcmdsd: %s (failure %u) at native frame %" PRIu64
        ", channel %u, coordinate %u, value %.17g, observed peak %.17g; "
        "no attenuation estimate for this failure; output block discarded",
        (unsigned)r.failure<array_length(failures)?failures[r.failure]:"unknown failure",
        (unsigned)r.failure,r.first_bad_frame,r.channel,r.coordinate,
        r.failure_value,r.peak);
  }
  return LSX_EFF_FATAL;
}
/* Reference words: from the adjacent decoder's FIFO (transcode without
 * graph effects) or, in the DSD zero-spill lane, with the graph words. */
static int pair_mode(const lsx_pcmdsd_private *p)
{
  return p->reference_source || p->lane;
}
static const lsx_dsd_int32_pair *pair_peek(sox_effect_t *e,size_t n)
{
  lsx_pcmdsd_private *p=e->priv;
  if (p->lane) return n<=p->lane_n-p->lane_pos ? p->lane_pairs+p->lane_pos : NULL;
  return lsx_dsdpcm_reference_peek(p->reference_source+e->flow,n);
}
static int pair_consume(sox_effect_t *e,size_t n)
{
  lsx_pcmdsd_private *p=e->priv;
  if (p->lane) {
    if (n>p->lane_n-p->lane_pos) return 0;
    p->lane_pos+=n;
    return 1;
  }
  return lsx_dsdpcm_reference_consume(p->reference_source+e->flow,n);
}
static int pair_empty(sox_effect_t *e)
{
  lsx_pcmdsd_private *p=e->priv;
  if (p->lane) return p->lane_pos==p->lane_n;
  return lsx_dsdpcm_reference_empty(p->reference_source+e->flow);
}
static int graph_pair_input(sox_effect_t *e,const sox_sample_t *in,size_t n)
{
  lsx_pcmdsd_private *p=e->priv;
  const lsx_dsd_int32_pair *v=pair_peek(e,n);
  if (n && !v) return 0;
  for (size_t i=0;i<n;++i) {
    if (in[i]!=v[i].continued) return 0;
    p->encoder->edge_pair->legacy_input[i]=(lsx_rate_pair){
      (double)v[i].reference/SOX_SAMPLE_MAX,(double)v[i].continued/SOX_SAMPLE_MAX};
  }
  return 1;
}
/* Streaming exact-peak scan over the SAME interpolation path as the actual
 * encoder. No modulator decisions are produced during this pass. A PCM-rate
 * temporary file, rather than an unbounded in-memory array or native-rate
 * spool, makes the two passes work with long albums and pipes. */
static int scan_flow(sox_effect_t *e,const sox_sample_t *in,size_t count)
{
  lsx_pcmdsd_private *p=e->priv;
  sox_sample_t discard[PCMDSD_NATIVE_BATCH];
  size_t used=0;
  const size_t width=pair_mode(p)?sizeof(lsx_dsd_int32_pair):sizeof(*in);
  if ((uint64_t)count>(uint64_t)INT64_MAX/width-p->scan_frames) {
    lsx_fail("pcmdsd: headroom input spool extent exceeds signed file offsets");
    return LSX_EFF_FATAL;
  }
  if (lsx_dsd_spool_reserve(p->scan_file,(uint64_t)count*width,&p->memory_file_bytes))
    return LSX_EFF_FATAL;
  const void *spool_words=pair_mode(p)? (const void *)pair_peek(e,count):in;
  if (count && (!spool_words || fwrite(spool_words,width,count,p->scan_file)!=count)) {
    lsx_fail("pcmdsd: cannot spool headroom input: %s",strerror(errno));
    return LSX_EFF_FATAL;
  }
  p->scan_frames+=(uint64_t)count;
  while (used<count) {
    double input[PCMDSD_BATCH];
    size_t i,n=min(count-used,(size_t)PCMDSD_BATCH),out_n=array_length(discard);
    sox_dsd_status_t rc;
    if (pair_mode(p)) {
      if (!graph_pair_input(e,in+used,n)) {lsx_fail("pcmdsd: reference FIFO disagrees with scan graph");return LSX_EFF_FATAL;}
      rc=lsx_pcmdsd_process_pair(p->encoder,p->encoder->edge_pair->legacy_input,&n,discard,&out_n);
      if (!pair_consume(e,n)) return LSX_EFF_FATAL;
    } else {
      for (i=0;i<n;++i) input[i]=(double)in[used+i]/SOX_SAMPLE_MAX;
      rc=lsx_pcmdsd_process(p->encoder,input,&n,discard,&out_n);
    }
    if (rc!=SOX_DSD_NEED_INPUT && rc!=SOX_DSD_NEED_OUTPUT)
      return effect_failure(e);
    if (!n && !out_n) {
      fail_stream(p->encoder,LSX_PCMDSD_STREAM_ERROR,0,UINT_MAX);
      return effect_failure(e);
    }
    used+=n;
  }
  return SOX_SUCCESS;
}

/* SoX drains a scanning effect only after all channel flows received EOF.
 * Like gain -n, flow 0 can then inspect all per-channel previews and apply
 * ONE common attenuation; no stereo balance change or input reread occurs. */
static int start_headroom_replay(sox_effect_t *e)
{
  sox_effect_t *first=e-e->flow;
  size_t i;
  double peak=0., gain;
  for (i=0;i<e->flows;i++) {
    sox_effect_t *f=first+i;
    lsx_pcmdsd_private *p=f->priv;
    sox_sample_t discard[PCMDSD_NATIVE_BATCH];
    sox_dsd_status_t rc;
    lsx_pcmdsd_report r;
    do {
      size_t n=array_length(discard);
      rc=lsx_pcmdsd_finish(p->encoder,discard,&n);
      if (rc!=SOX_DSD_DONE && rc!=SOX_DSD_NEED_OUTPUT)
        return effect_failure(f);
      if (rc==SOX_DSD_NEED_OUTPUT && !n) {
        lsx_fail("pcmdsd: headroom scan could not finish");
        return LSX_EFF_FATAL;
      }
    } while (rc!=SOX_DSD_DONE);
    if (lsx_pcmdsd_report_get(p->encoder,&r)!=SOX_DSD_OK) return LSX_EFF_FATAL;
    if (r.input_frames!=p->scan_frames) {
      lsx_fail("pcmdsd: headroom scan extent does not match input spool");
      return LSX_EFF_FATAL;
    }
    if (r.peak>peak) peak=r.peak;
  }
  /* Use the measured peak after BOTH SRC stages and the FIR. The tiny
   * round-off allowance is < 1e-10 dB, not arbitrary programme headroom. */
  {
    double ceiling=lsx_pcmdsd_profile_clip_ceiling(((lsx_pcmdsd_private *)first->priv)->encoder->profile);
    gain=peak>ceiling ? (ceiling*(1.-1e-12))/peak : 1.;
  }
  lsx_report("pcmdsd: measured interpolated peak %.12g; headroom cut %.9g dB across %zu channel(s)",
      peak,-20.*log10(gain),e->flows);
  for (i=0;i<e->flows;i++) {
    sox_effect_t *f=first+i;
    lsx_pcmdsd_private *p=f->priv;
    lsx_pcmdsd *fresh=NULL;
    const lsx_pcmdsd_profile *profile=p->encoder->profile;
    uint32_t source;
    sox_dsd_status_t rc;
    if (!lsx_dsd_integer_rate(f->in_signal.rate,&source)) return LSX_EFF_FATAL;
    lsx_pcmdsd_destroy(p->encoder);p->encoder=NULL;
    /* Flow zero has already created the pristine replay banks. The
     * remaining scan contexts retain their old banks until destroyed. */
    rc=create_profile(source,profile,p->resolved_reference,(unsigned)f->flow,
        (unsigned)f->flows,profile->sdm7?p->options.sdm7_workers:p->options.sdm12_workers,
        pair_mode(p)?PCMDSD_PAIR_LEGACY:PCMDSD_LEGACY_EFFECT,
        i?((lsx_pcmdsd_private *)first->priv)->encoder:NULL,&fresh);
    if (rc!=SOX_DSD_OK) {
      lsx_fail("pcmdsd: cannot start headroom replay (status %d)",(int)rc);
      return LSX_EFF_FATAL;
    }
    p->encoder=fresh;
    p->applied_gain=gain;
    lsx_pcmdsd_set_gain(fresh,gain);
    lsx_pcmdsd_set_clip(fresh,p->options.clip==LSX_DSD_CLIP_WARN);
    if (fseek(p->scan_file,0,SEEK_SET)) {
      lsx_fail("pcmdsd: cannot rewind headroom input: %s",strerror(errno));
      return LSX_EFF_FATAL;
    }
    p->scan_started=1;
  }
  return SOX_SUCCESS;
}

/* The effects scheduler visits consecutive flows in order without OpenMP,
 * or with use_threads disabled. Threaded effects retain disjoint core
 * allocations and must never move an active or potentially active pool. */
static void serial_effect_handoff(sox_effect_t *e)
{
  lsx_pcmdsd_private *p=e->priv;
  if (e->flows<=1 || !p->encoder || !p->encoder->sdm7) return;
#ifdef HAVE_OPENMP
  if (sox_globals.use_threads) return;
#endif
  {
    sox_effect_t *previous=e->flow?e-1:e+e->flows-1;
    lsx_pcmdsd_private *prior=previous->priv;
    lsx_pcmdsd_serial_handoff(p->encoder,prior->encoder);
  }
}

int lsx_pcmdsd_flow(sox_effect_t *e,const sox_sample_t *in,sox_sample_t *out,
    size_t *ni,size_t *no)
{
  lsx_pcmdsd_private *p=e->priv;
  double input[PCMDSD_BATCH];
  size_t available=*ni,capacity=*no,used=0,produced=0;
  *ni=*no=0;
  if (p->scan_failed) return LSX_EFF_FATAL;
  /* An offered block consists of real source frames. Refuse a crossing
   * block before DSP or spool writes, even if only part of it could be
   * processed in this call. No output from that block is published. */
  if (p->legacy_frame_limit && (p->scan_frames>p->legacy_frame_limit ||
      (uint64_t)available>p->legacy_frame_limit-p->scan_frames)) {
    p->scan_failed=1;
    lsx_fail("pcmdsd: unknown-length legacy input exceeds the 24-hour storage limit; use known-length input or --precision 64");
    return LSX_EFF_FATAL;
  }
  if (p->scan_file) {
    if (scan_flow(e,in,available)!=SOX_SUCCESS) {
      p->scan_failed=1;return LSX_EFF_FATAL;
    }
    *ni=available;
    return SOX_SUCCESS;
  }
  if (!capacity) return SOX_SUCCESS;
  serial_effect_handoff(e);
  do {
    size_t i,n=min(available-used,(size_t)PCMDSD_BATCH),got=capacity;
    sox_dsd_status_t rc;
    if (pair_mode(p)) {
      if (!graph_pair_input(e,in+used,n)) {lsx_fail("pcmdsd: reference FIFO disagrees with graph");return LSX_EFF_FATAL;}
      rc=lsx_pcmdsd_process_pair(p->encoder,p->encoder->edge_pair->legacy_input,&n,out,&got);
      if (!pair_consume(e,n)) return LSX_EFF_FATAL;
    } else {
      for (i=0;i<n;++i) input[i]=(double)in[used+i]/SOX_SAMPLE_MAX;
      rc=lsx_pcmdsd_process(p->encoder,input,&n,out,&got);
    }
    if (rc!=SOX_DSD_NEED_INPUT && rc!=SOX_DSD_NEED_OUTPUT)
      return effect_failure(e);
    used+=n;produced=got;
    /* The effects scheduler may start drain after a no-output call once the
     * upstream source reaches EOF. Consume ALL offered PCM before returning
     * without output, not just one normalization batch. Returning after the
     * first produced block also preserves the core's failure-commit boundary. */
    if (!n && !got && used<available) {
      fail_stream(p->encoder,LSX_PCMDSD_STREAM_ERROR,0,UINT_MAX);
      return effect_failure(e);
    }
  } while (!produced && used<available);
  if (p->legacy_frame_limit) p->scan_frames+=(uint64_t)used;
  *ni=used;*no=produced;return SOX_SUCCESS;
}

static int replay_drain(sox_effect_t *e,sox_sample_t *out,size_t *no)
{
  lsx_pcmdsd_private *p=e->priv;
  size_t capacity=*no;
  *no=0;
  if (!p->scan_started && start_headroom_replay(e)!=SOX_SUCCESS) {
    /* The scheduler still visits other flows before noticing the fatal
     * status. Do not attempt a second multi-flow replay initialization. */
    sox_effect_t *first=e-e->flow;
    for (size_t i=0;i<e->flows;++i)
      ((lsx_pcmdsd_private *)first[i].priv)->scan_failed=1;
    return LSX_EFF_FATAL;
  }
  while (1) {
    if (p->replay_pos<p->replay_size) {
      double input[PCMDSD_BATCH];
      size_t i,n=p->replay_size-p->replay_pos,got=capacity;
      sox_dsd_status_t rc;
      if (pair_mode(p)) {
        pcmdsd_edge_pair *edge=p->encoder->edge_pair;
        for (i=0;i<n;++i) {
          const lsx_dsd_int32_pair *v=&edge->legacy_replay[p->replay_pos+i];
          edge->legacy_input[i]=(lsx_rate_pair){(double)v->reference/SOX_SAMPLE_MAX,(double)v->continued/SOX_SAMPLE_MAX};
        }
        rc=lsx_pcmdsd_process_pair(p->encoder,edge->legacy_input,&n,out,&got);
      } else {
        for (i=0;i<n;++i) input[i]=(double)p->replay[p->replay_pos+i]/SOX_SAMPLE_MAX;
        rc=lsx_pcmdsd_process(p->encoder,input,&n,out,&got);
      }
      if (rc!=SOX_DSD_NEED_INPUT && rc!=SOX_DSD_NEED_OUTPUT)
        return effect_failure(e);
      if (!n && !got) {
        fail_stream(p->encoder,LSX_PCMDSD_STREAM_ERROR,0,UINT_MAX);
        return effect_failure(e);
      }
      p->replay_pos+=n;
      if (got) {*no=got;return SOX_SUCCESS;}
      continue;
    }
    if (!p->replay_eof) {
      size_t want=(size_t)min(p->scan_frames-p->replay_read,(uint64_t)array_length(p->replay));
      p->replay_pos=0;
      p->replay_size=pair_mode(p)?fread(p->encoder->edge_pair->legacy_replay,sizeof(lsx_dsd_int32_pair),want,p->scan_file):
          fread(p->replay,sizeof(*p->replay),want,p->scan_file);
      if (ferror(p->scan_file)) {
        lsx_fail("pcmdsd: cannot replay headroom input: %s",strerror(errno));
        return LSX_EFF_FATAL;
      }
      if (p->replay_size!=want) {
        lsx_fail("pcmdsd: truncated headroom input spool");
        return LSX_EFF_FATAL;
      }
      p->replay_read+=want;
      if (want) continue;
      /* EOF is valid only at the exact admitted byte extent, including
       * detection of a partial extra sample. Retire the spool before
       * successful drain completion; stop callbacks cannot report failure. */
      if (fgetc(p->scan_file)!=EOF) {
        lsx_fail("pcmdsd: surplus data in headroom input spool");
        return LSX_EFF_FATAL;
      }
      if (ferror(p->scan_file)) {
        lsx_fail("pcmdsd: cannot verify headroom input EOF: %s",strerror(errno));
        return LSX_EFF_FATAL;
      }
      {
        FILE *file=p->scan_file;
        p->scan_file=NULL;
        if (lsx_dsd_spool_close(file,&p->memory_file_bytes)!=0) {
          lsx_fail("pcmdsd: cannot close headroom input spool: %s",strerror(errno));
          return LSX_EFF_FATAL;
        }
      }
      p->replay_eof=1;
    }
    {
      sox_dsd_status_t rc=lsx_pcmdsd_finish(p->encoder,out,&capacity);
      if (rc!=SOX_DSD_NEED_OUTPUT && rc!=SOX_DSD_DONE)
        return effect_failure(e);
      *no=capacity;
      return rc==SOX_DSD_DONE?SOX_EOF:SOX_SUCCESS;
    }
  }
}

int lsx_pcmdsd_drain(sox_effect_t *e,sox_sample_t *out,size_t *no)
{
  lsx_pcmdsd_private *p=e->priv;
  sox_dsd_status_t rc;
  if (p->scan_failed) {*no=0;return LSX_EFF_FATAL;}
  if (pair_mode(p) && !pair_empty(e)) {
    *no=0;lsx_fail("pcmdsd: unconsumed reference graph samples at EOF");return LSX_EFF_FATAL;
  }
  serial_effect_handoff(e);
  if (p->scan_file) {
    int status=replay_drain(e,out,no);
    if (status==LSX_EFF_FATAL) {p->scan_failed=1;*no=0;}
    return status;
  }
  rc=lsx_pcmdsd_finish(p->encoder,out,no);
  if (rc!=SOX_DSD_NEED_OUTPUT && rc!=SOX_DSD_DONE) {*no=0;return effect_failure(e);}
  return rc==SOX_DSD_DONE?SOX_EOF:SOX_SUCCESS;
}
void lsx_pcmdsd_warn_workers(const lsx_pcmdsd *p)
{
  lsx_pcmdsd_report r={0};
  if (!p || lsx_pcmdsd_report_get(p,&r)!=SOX_DSD_OK) return;
  if (p->sdm7) {
    lsx_report("pcmdsd: SDM-7 channel %u, %s, workers requested %u, actual min/max %u/%u across %" PRIu64 " eligible calls",
        r.channel+1,lsx_pcmdsd_kernel_name(p),r.sdm7_workers_requested,r.sdm7_workers_min,r.sdm7_workers_max,r.sdm7_worker_calls);
    if (r.sdm7_worker_calls && r.sdm7_workers_min<r.sdm7_workers_requested)
      lsx_warn("SDM-7 channel %u: workers requested %u, effective %u (minimum over eligible calls); backend or permitted physical cores limit workers",
          r.channel+1,r.sdm7_workers_requested,r.sdm7_workers_min);
    return;
  }
  if (!p->sdm12) return;
  if (p->sdm12) lsx_report("pcmdsd: SDM-12 channel %u, %s, workers requested %u, actual min/max %u/%u across %" PRIu64 " eligible calls",
      r.channel+1,lsx_pcmdsd_kernel_name(p),r.sdm12_workers_requested,
      r.sdm12_workers_min,r.sdm12_workers_max,r.sdm12_worker_calls);
  if (p->sdm12 && r.sdm12_worker_calls &&
      r.sdm12_workers_min<r.sdm12_workers_requested) {
    const char *reason=lsx_sdm12_stream_shortfall_reason(p->sdm12);
    lsx_warn("SDM-12 channel %u: workers requested %u, effective %u (minimum over eligible calls): %s; encoding continues",
        r.channel+1,r.sdm12_workers_requested,r.sdm12_workers_min,
        reason?reason:"cause unknown");
  }
}

void lsx_pcmdsd_warn_sdm10(const lsx_pcmdsd *p)
{
  if (p && p->profile->sdm10 && p->sdm10.interventions)
    lsx_warn("SDM-10 channel %u: %" PRIu64 " guard interventions; encoding continued with guarded decisions",
        p->report.channel+1,p->sdm10.interventions);
}

int lsx_pcmdsd_stop(sox_effect_t *e)
{
  lsx_pcmdsd_private *p=e->priv;
  lsx_pcmdsd_report r={0};
  if (p->encoder) {
    lsx_pcmdsd_report_get(p->encoder,&r);
    lsx_dsd_report_note_encode(p->encoder);
    lsx_pcmdsd_warn_workers(p->encoder);
    lsx_pcmdsd_warn_sdm10(p->encoder);
    lsx_pcmdsd_destroy(p->encoder);p->encoder=NULL;
  }
  if (p->scan_file) {lsx_dsd_spool_close(p->scan_file,&p->memory_file_bytes);p->scan_file=NULL;}
  free(p->lane_pairs);p->lane_pairs=NULL;p->lane_cap=p->lane_n=p->lane_pos=0;
  if (r.clipped_native_samples)
    lsx_warn("clipped %" PRIu64 " interpolated samples on channel %u at %.3g native input ceiling; use --headroom DB or --auto-headroom to avoid clipping",
        r.clipped_native_samples,(unsigned)e->flow+1,
        r.clip_ceiling_applied);
  return SOX_SUCCESS;
}

/* DSD zero-spill lane: pcmdsd consumes (reference, continued) words. */
void lsx_pcmdsd_enable_lane(sox_effect_t *e)
{
  ((lsx_pcmdsd_private *)e->priv)->lane=1;
}

int lsx_pcmdsd_flow_lane(sox_effect_t *e,const sox_sample_t *in,
    const sox_sample_t *ref,sox_sample_t *out,size_t *ni,size_t *no)
{
  lsx_pcmdsd_private *p=e->priv;
  size_t i,offered=*ni;
  int st;
  if (!p->lane) {lsx_fail("pcmdsd: lane flow without lane mode");return LSX_EFF_FATAL;}
  if (offered>p->lane_cap) {
    lsx_dsd_int32_pair *a=realloc(p->lane_pairs,offered*sizeof(*a));
    if (!a) {lsx_fail("pcmdsd: out of memory");return LSX_EFF_FATAL;}
    p->lane_pairs=a;p->lane_cap=offered;
  }
  for (i=0;i<offered;++i) p->lane_pairs[i]=(lsx_dsd_int32_pair){ref[i],in[i]};
  p->lane_n=offered;p->lane_pos=0;
  st=lsx_pcmdsd_flow(e,in,out,ni,no);
  /* Every graph word taken must have taken its reference word with it. */
  if (st!=LSX_EFF_FATAL && p->lane_pos!=*ni) {
    lsx_fail("pcmdsd: lane reference words out of step");st=LSX_EFF_FATAL;
  }
  p->lane_n=p->lane_pos=0;
  return st;
}
