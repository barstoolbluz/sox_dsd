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
#include "dsd_resonator.h"
#include "dsd_coremath_gain.h"

#include "dsd_sdm12.h"
#include "dsd_sdm7.h"
#include "sdm10/sdm10.h"
/* R4 qualified opt_auto exposes this read-only dispatch query. */
extern const char *sdm10_perf_kernel(void);
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__)) && FLT_EVAL_METHOD == 0
#include <immintrin.h>
#define R7_PAIR_PEAK_AVX2 1
#endif

#define PCMDSD_BATCH 256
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
  unsigned guarded, finishing, done, source_done;
  lsx_rate_f64_t *source, *interpolator;
  double *ring;
  pcmdsd_edge_pair *edge_pair;
  size_t head;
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
#ifdef R7_PAIR_PEAK_AVX2
  unsigned sdm1024_pair_peak_avx2; /* immutable, VL dispatch only */
#endif
  uint64_t native_received;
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

static size_t edge_pair_bytes(const lsx_pcmdsd *p)
{return p->edge_pair?sizeof(*p->edge_pair)+2*p->profile->taps*sizeof(double):0;}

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
#ifdef R7_PAIR_PEAK_AVX2
    p->sdm1024_pair_peak_avx2=!strcmp(p->sdm1024.pair_backend,"sdm1024-pair-vl");
#endif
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

static sox_dsd_status_t resonate(lsx_pcmdsd *p, const double *input,
    sox_sample_t *output, uint8_t *packed,size_t at,size_t n)
{
  size_t i,done=0,bad=n;
  int rc=LSX_DSD_RESONATOR_OK;
  for (i=0;i<n;++i) {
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
    for (i=0;i<m;++i) {
      if (fabs(in[done+i])>p->report.peak) p->report.peak=fabs(in[done+i]);
    }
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
  if (p->profile->sdm1024) return modulate_sdm1024(p,input,output,packed,at,n);
  if (p->profile->sdm256_r5) return modulate_sdm256(p,input,output,packed,at,n);
  if (p->profile->sdm10) return modulate_sdm10(p,input,output,packed,at,n);
  if (p->sdm12 || p->sdm7 || p->profile->sdm512_r15) return SOX_DSD_UNSUPPORTED; /* needs streaming lookahead */
  if (p->profile->resonator) return resonate(p,input,output,packed,at,n);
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

static int feed_fir(lsx_pcmdsd *p, double x, double *out)
{
  size_t L=p->profile->taps,head=p->head;
  p->ring[head]=p->ring[head+L]=x;
  p->head=head+1==L?0:head+1;
  if (++p->fir_received<=L/2) return 0;
  *out=lsx_dsd_fir_scalar(p->profile->prefilter,L,p->ring+head+1,0);
  ++p->fir_produced;
  return 1;
}

/* Both histories use the original FIR reduction and the same index.
 * An unchanged window therefore produces the exact reference word. */
static int feed_fir_pair(lsx_pcmdsd *p,lsx_rate_pair x)
{
  size_t L=p->profile->taps,head=p->head;
  double *ring=p->edge_pair->reference_ring;
  lsx_rate_pair *out=&p->edge_pair->filtered[p->filtered_n];
  ring[head]=ring[head+L]=x.reference;
  if (!feed_fir(p,x.continued,&out->continued)) return 0;
  out->reference=lsx_dsd_fir_scalar(p->profile->prefilter,L,ring+head+1,0);
  p->filtered[p->filtered_n]=out->continued;
  return 1;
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
  if (p->profile->sdm512_r15) {
    int status;
    for (j=0;j<n;++j)
      if (isfinite(in[j]) && fabs(in[j])>p->report.peak) p->report.peak=fabs(in[j]);
    status=lsx_sdm512_push(&p->sdm512,in,n);
    if (status) return predictive_failure(p,status);
    p->native_received+=n;return SOX_DSD_OK;
  }

  for (j=0;j<n;++j) {
    if (!isfinite(in[j])) {
      fail_stream(p,LSX_PCMDSD_INPUT_NONFINITE,in[j],UINT_MAX);
      p->report.first_bad_frame=p->native_received+j;return p->error;
    }
    if (fabs(in[j])>p->report.peak) p->report.peak=fabs(in[j]);
    if (fabs(in[j])>.5) {
      fail_stream(p,LSX_PCMDSD_INTERPOLATION_OVERLOAD,in[j],UINT_MAX);
      p->report.first_bad_frame=p->native_received+j;return p->error;
    }
  }
  {
    int status=p->sdm7?lsx_sdm7_stream_push(p->sdm7,in,&take):lsx_sdm12_stream_push(p->sdm12,in,&take);
    if (status || take!=n) return predictive_failure(p,status?status:(p->sdm7?LSX_SDM7_ARGUMENT:BEAM_INVARIANT));
  }
  p->native_received+=n;return SOX_DSD_OK;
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
  int predictive=(p->sdm12 || p->sdm7 || r15) && !p->peak_only;
  *input_n=*output_n=0;
  if (p->error) return p->error;
  if (p->done) return finish?SOX_DSD_DONE:SOX_DSD_BAD_ARGUMENT;
  if (!capacity) return SOX_DSD_NEED_OUTPUT;
  if ((!output && !raw_native && !packed) || (!input && available)) return p->error=SOX_DSD_BAD_ARGUMENT;
  if (!finish && p->finishing) return p->error=SOX_DSD_BAD_ARGUMENT;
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
        for (j=0;j<got;++j) native[j]*=p->scale*p->gain;
        observe(p,LSX_PCMDSD_STAGE_SCALED,native,got);
        /* A clipped interpolated overshoot is a recoverable user-level
         * amplitude condition. Keep certified SDM state/nonfinite guards
         * fail-closed. Core clients stay strict unless the CLI enables it. */
        if (p->clip_overload && !p->peak_only)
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
      while (p->working_pos<p->working_n && p->filtered_n<PCMDSD_BATCH) {
        size_t index=p->working_pos++;
        double x=p->working[index];
        if (!isfinite(x) || (edge && !isfinite(edge->working[index].reference))) {
          fail_stream(p,LSX_PCMDSD_INPUT_NONFINITE,x,UINT_MAX);goto failed;
        }
        if (edge?feed_fir_pair(p,edge->working[index]):feed_fir(p,x,&p->filtered[p->filtered_n])) ++p->filtered_n;
      }
      if (finish && p->source_done && p->working_pos==p->working_n)
        while (p->fir_produced<p->working_limit && p->filtered_n<PCMDSD_BATCH)
          if (edge?feed_fir_pair(p,(lsx_rate_pair){0.,0.}):feed_fir(p,0.,&p->filtered[p->filtered_n])) ++p->filtered_n;
      if (p->filtered_n) {
        observe(p,LSX_PCMDSD_STAGE_PREFILTER,p->filtered,p->filtered_n);
        continue;
      }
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
            fail_stream(p,LSX_PCMDSD_INPUT_NONFINITE,v,UINT_MAX);goto failed;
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
  fail_stream(p,LSX_PCMDSD_STREAM_ERROR,0,UINT_MAX);
failed:
  *input_n=used;*output_n=0; /* discard ALL output from this call */
  return p->error;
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
      p->profile->sdm10 || p->profile->resonator || p->sdm7 || p->sdm12);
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
#ifdef R7_PAIR_PEAK_AVX2
/* The packed paired controller has accepted every word in this block. The
 * peak is an absolute finite maximum, not a floating-point sum. Evaluate the
 * planar buffers already available here, with no interleaved scalar rescan.
 * Do not use this shortcut on a rejected prefix or a different backend. */
__attribute__((target("avx2"))) static void r7_pair_peak(lsx_pcmdsd *l,lsx_pcmdsd *r,
    const double *a,const double *b,size_t n)
{
  const __m256d sign=_mm256_set1_pd(-0.);
  __m256d pl=_mm256_setzero_pd(),pr=pl;
  size_t i=0;
  double vl[4],vr[4];
  for(;i+4<=n;i+=4){
    pl=_mm256_max_pd(pl,_mm256_andnot_pd(sign,_mm256_loadu_pd(a+i)));
    pr=_mm256_max_pd(pr,_mm256_andnot_pd(sign,_mm256_loadu_pd(b+i)));
  }
  _mm256_storeu_pd(vl,pl);_mm256_storeu_pd(vr,pr);
  for(unsigned j=0;j<4;++j){if(vl[j]>l->report.peak)l->report.peak=vl[j];if(vr[j]>r->report.peak)r->report.peak=vr[j];}
  for(;i<n;++i){if(fabs(a[i])>l->report.peak)l->report.peak=fabs(a[i]);if(fabs(b[i])>r->report.peak)r->report.peak=fabs(b[i]);}
  l->sdm.frames=l->sdm1024.state.frames;r->sdm.frames=r->sdm1024.state.frames;
}
#endif
/* Both independent SRC pipelines produce the same count from the same timebase.
 * Only the shared-prefix kernel commits physical states. The coordinator never
 * publishes output from a failed call. Raw generation is bounded to one block. */
static sox_dsd_status_t pair_pump(lsx_pcmdsd *l,lsx_pcmdsd *r,
    const void *il,const void *ir,size_t *ni,sox_sample_t *ol,sox_sample_t *orr,size_t *no,int finish,uint8_t *packed)
{
  double a[LSX_SDM1024_BATCH],b[LSX_SDM1024_BATCH],x[2*LSX_SDM1024_BATCH];
  uint8_t scratch[2*((LSX_SDM1024_BATCH+7)/8)]={0};
  uint8_t *bits=packed?packed:scratch;
  size_t nl=*ni,nr=*ni,ml=*no,mr=*no,k,i,stride=(LSX_SDM1024_BATCH+7)/8;
  sox_dsd_status_t al,ar;
  *ni=*no=0;
  if (!lsx_pcmdsd_sdm1024_pair_supported(l,r) || ml>LSX_SDM1024_BATCH) return SOX_DSD_BAD_ARGUMENT;
  l->sdm1024_paired=r->sdm1024_paired=1;
  al=pump(l,il,&nl,NULL,&ml,finish,a,NULL);
  ar=pump(r,ir,&nr,NULL,&mr,finish,b,NULL);
  if (al!=SOX_DSD_NEED_INPUT && al!=SOX_DSD_NEED_OUTPUT && al!=SOX_DSD_DONE) return al;
  if (ar!=SOX_DSD_NEED_INPUT && ar!=SOX_DSD_NEED_OUTPUT && ar!=SOX_DSD_DONE) return ar;
  if (nl!=nr || ml!=mr || al!=ar) return fail_stream(l,LSX_PCMDSD_STREAM_ERROR,0,UINT_MAX);
  if (ml) {
    for (i=0;i<ml;++i) {x[2*i]=a[i];x[2*i+1]=b[i];}
    k=lsx_sdm1024_process_pair(&l->sdm1024,&r->sdm1024,x,ml,bits,stride);
#ifdef R7_PAIR_PEAK_AVX2
    if (packed && l->sdm1024_pair_peak_avx2 && r->sdm1024_pair_peak_avx2 &&
        k==ml && !l->sdm1024.state.status && !r->sdm1024.state.status)
      r7_pair_peak(l,r,a,b,k);
    else
#endif
    {
    sdm1024_output(l,x,2,bits,ol,k,k+(k<ml && l->sdm1024.state.status && l->sdm1024.state.status!=6));
    sdm1024_output(r,x+1,2,bits+stride,orr,k,k+(k<ml && r->sdm1024.state.status && r->sdm1024.state.status!=6));
    }
    if (l->sdm1024.state.status || r->sdm1024.state.status || k!=ml) {
      if (l->sdm1024.state.status) sdm1024_failure(l,k<ml?a[k]:0.);
      if (r->sdm1024.state.status) sdm1024_failure(r,k<ml?b[k]:0.);
      if (!l->error && !r->error) fail_stream(l,LSX_PCMDSD_STREAM_ERROR,0,UINT_MAX);
      /* Both streams terminal, but only actual failing lanes report a
       * controller rejection. The successful peer retains its prefix. */
      l->error=r->error=SOX_DSD_NUMERIC_ERROR;
      return SOX_DSD_NUMERIC_ERROR;
    }
  }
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
/* R11 complete-channel snapshot, narrowed to controllers with inline
 * mutable state. The pointers in saved refer only to this quiescent core's
 * SRCs, ring or immutable plans; never copy a live predictive pool. */
struct lsx_pcmdsd_fast_checkpoint {
  const lsx_pcmdsd *owner;
  lsx_pcmdsd saved;
  lsx_rate_f64_checkpoint *source,*interpolator;
  int valid;
  double ring[];
};
int lsx_pcmdsd_fast_batch_supported(const lsx_pcmdsd *p)
{
  const lsx_pcmdsd_profile *q;
  if (!p || p->observer || p->admitted || p->peak_only || p->sdm7 || p->sdm12)
    return 0;
  q=p->profile;
  return (q->native_hz==2822400u && (q->sdm10 ||
          (q->resonator && !strcmp(q->id,LSX_DSD_V3_DSD64_ID)))) ||
      (q->native_hz==5644800u && q->resonator && !strcmp(q->id,LSX_DSD_V3_DSD128_ID)) ||
      (q->native_hz==11289600u && q->sdm256_r5 && !strcmp(q->id,LSX_DSD_R5_DSD256_ID));
}
size_t lsx_pcmdsd_fast_checkpoint_bytes(const lsx_pcmdsd_fast_checkpoint *b)
{
  size_t n,a,c;
  if (!b) return 0;
  n=sizeof(*b)+2*b->owner->profile->taps*sizeof(double)+edge_pair_bytes(b->owner);
  a=lsx_rate_f64_checkpoint_bytes(b->source);c=lsx_rate_f64_checkpoint_bytes(b->interpolator);
  return a>SIZE_MAX-n || c>SIZE_MAX-n-a ? SIZE_MAX : n+a+c;
}
void lsx_pcmdsd_fast_checkpoint_destroy(lsx_pcmdsd_fast_checkpoint *b)
{
  if (!b) return;
  lsx_rate_f64_checkpoint_destroy(b->source);
  lsx_rate_f64_checkpoint_destroy(b->interpolator);lsx_dsd_free(b);
}
int lsx_pcmdsd_fast_save(const lsx_pcmdsd *p,lsx_pcmdsd_fast_checkpoint **out,
    const lsx_pcmdsd_fast_checkpoint *previous,size_t byte_limit)
{
  lsx_pcmdsd_fast_checkpoint *b;
  size_t n,a,c,ring_bytes;
  if (!out || !lsx_pcmdsd_fast_batch_supported(p)) return 0;
  b=*out;
  if ((b && b->owner!=p) || (previous && (previous==b || previous->owner!=p || !previous->valid))) return 0;
  ring_bytes=2*p->profile->taps*sizeof(double);n=sizeof(*b)+ring_bytes+edge_pair_bytes(p);
  a=lsx_rate_f64_checkpoint_required(p->source,b?b->source:NULL,previous?previous->source:NULL);
  c=lsx_rate_f64_checkpoint_required(p->interpolator,b?b->interpolator:NULL,previous?previous->interpolator:NULL);
  if (n>byte_limit || a>byte_limit-n || c>byte_limit-n-a) return 0;
  if (!b) {
    b=lsx_dsd_calloc(1,n);if (!b) return 0;
    b->owner=p;*out=b;
  }
  b->valid=0;
  if (!lsx_rate_f64_save_after(p->source,&b->source,previous?previous->source:NULL) ||
      !lsx_rate_f64_save_after(p->interpolator,&b->interpolator,previous?previous->interpolator:NULL)) return 0;
  b->saved=*p;memcpy(b->ring,p->ring,ring_bytes);
  if (p->edge_pair) memcpy((char *)b->ring+ring_bytes,p->edge_pair,edge_pair_bytes(p));
  b->valid=1;
  return 1;
}
int lsx_pcmdsd_fast_restore(lsx_pcmdsd *p,lsx_pcmdsd_fast_checkpoint *b)
{
  if (!p || !b || !b->valid || b->owner!=p ||
      !lsx_rate_f64_restore_ready(p->source,b->source) ||
      !lsx_rate_f64_restore_ready(p->interpolator,b->interpolator)) return 0;
  *p=b->saved;
  memcpy(p->ring,b->ring,2*p->profile->taps*sizeof(double));
  if (p->edge_pair) memcpy(p->edge_pair,b->ring+2*p->profile->taps,edge_pair_bytes(p));
  lsx_rate_f64_restore(p->source,b->source);
  lsx_rate_f64_restore(p->interpolator,b->interpolator);b->valid=0;return 1;
}

/* Private read-only qualification witness: all numerical controller state
 * for these inline families, without opaque plan or monitor pointers. */
size_t lsx_pcmdsd_fast_state_get(const lsx_pcmdsd *p,void *out,size_t capacity)
{
  const void *state;size_t n;
  if (!lsx_pcmdsd_fast_batch_supported(p)) return 0;
  if (p->profile->sdm10) {state=&p->sdm10;n=sizeof(p->sdm10);}
  else if (p->profile->sdm256_r5) {state=&p->sdm256.state;n=sizeof(p->sdm256.state);}
  else if (p->profile->native_hz==2822400u) {state=&p->resonator.u.dsd64;n=sizeof(p->resonator.u.dsd64);}
  else {state=&p->resonator.u.dsd128;n=sizeof(p->resonator.u.dsd128);}
  if (out && capacity>=n) memcpy(out,state,n);
  else if (out) return 0;
  return n;
}

size_t lsx_pcmdsd_predictive_state_get(const lsx_pcmdsd *p,void *out,size_t capacity)
{
  size_t n;
  if (!p) return 0;
  if (p->sdm7) {
    sdm7_state state={0};sdm7_stats stats={0};n=sizeof(state)+sizeof(stats);
    if (!out) return n;
    if (capacity<n) return 0;
    lsx_sdm7_stream_state(p->sdm7,&state,&stats);
    memcpy(out,&state,sizeof(state));memcpy((char *)out+sizeof(state),&stats,sizeof(stats));
    return n;
  }
  if (p->sdm12) {
    BeamState state={0};n=sizeof(state);
    if (!out) return n;
    if (capacity<n || lsx_sdm12_stream_state(p->sdm12,&state)!=BEAM_OK) return 0;
    memcpy(out,&state,n);return n;
  }
  return 0;
}
struct lsx_pcmdsd_predictive_checkpoint {
  const lsx_pcmdsd *owner;
  lsx_pcmdsd saved;
  lsx_rate_f64_checkpoint *source,*interpolator;
  lsx_sdm7_stream *sdm7;
  lsx_sdm12_stream *sdm12;
  int valid;
  double ring[];
};
int lsx_pcmdsd_predictive_safe(const lsx_pcmdsd *p)
{
  return p && p->profile && p->profile->native_hz==2822400u &&
      !p->observer && !p->admitted && !p->peak_only &&
      (p->sdm7?lsx_sdm7_stream_checkpoint_safe(p->sdm7):
       p->sdm12?lsx_sdm12_stream_checkpoint_safe(p->sdm12):0);
}
size_t lsx_pcmdsd_predictive_pending(const lsx_pcmdsd *p)
{
  return p && p->sdm7?lsx_sdm7_stream_pending(p->sdm7):
      p && p->sdm12?lsx_sdm12_stream_pending(p->sdm12):0;
}
/* Even draining the entire existing SRC cannot exceed the original
 * source-count holdback. If the offered block cannot fill the predictive
 * input queue, team creation and a large rollback copy buy no planning. */
int lsx_pcmdsd_predictive_may_plan(const lsx_pcmdsd *p,size_t offered)
{
  uint64_t allowed;
  size_t space;
  if (!p || (!p->sdm7 && !p->sdm12)) return 0;
  if (offered>UINT64_MAX-p->report.input_frames ||
      !lsx_dsd_count_convert(p->report.input_frames+offered,p->input_hz,
          p->profile->native_hz,&allowed) || allowed<p->native_received) return 1;
  space=p->sdm7?lsx_sdm7_stream_space(p->sdm7):lsx_sdm12_stream_space(p->sdm12);
  return allowed-p->native_received>=space;
}
int lsx_pcmdsd_prepare_sdm12_pair(lsx_pcmdsd *a,lsx_pcmdsd *b)
{return a && b && lsx_sdm12_stream_prepare_pair(a->sdm12,b->sdm12);}
int lsx_pcmdsd_sdm12_pair_ready(const lsx_pcmdsd *p)
{return p && lsx_sdm12_stream_pair_ready(p->sdm12);}
void lsx_pcmdsd_sdm12_pair_active(lsx_pcmdsd *p,int active)
{if (p) lsx_sdm12_stream_pair_active(p->sdm12,active);}
static size_t predictive_snapshot_fixed(const lsx_pcmdsd *p)
{return sizeof(lsx_pcmdsd_predictive_checkpoint)+2*p->profile->taps*sizeof(double)+edge_pair_bytes(p);}
size_t lsx_pcmdsd_predictive_checkpoint_bytes(const lsx_pcmdsd_predictive_checkpoint *b)
{
  size_t n,a,c,k;
  if (!b) return 0;
  n=predictive_snapshot_fixed(b->owner);
  k=b->sdm7?lsx_sdm7_stream_checkpoint_bytes():b->sdm12?lsx_sdm12_stream_checkpoint_bytes():0;
  a=lsx_rate_f64_checkpoint_bytes(b->source);c=lsx_rate_f64_checkpoint_bytes(b->interpolator);
  return k>SIZE_MAX-n || a>SIZE_MAX-n-k || c>SIZE_MAX-n-k-a ? SIZE_MAX : n+k+a+c;
}
void lsx_pcmdsd_predictive_checkpoint_destroy(lsx_pcmdsd_predictive_checkpoint *b)
{
  if (!b) return;
  lsx_rate_f64_checkpoint_destroy(b->source);
  lsx_rate_f64_checkpoint_destroy(b->interpolator);
  lsx_sdm7_stream_destroy(b->sdm7);lsx_sdm12_stream_destroy(b->sdm12);lsx_dsd_free(b);
}
int lsx_pcmdsd_predictive_save(const lsx_pcmdsd *p,lsx_pcmdsd_predictive_checkpoint **out,size_t byte_limit)
{
  lsx_pcmdsd_predictive_checkpoint *b;
  size_t n,k,a,c;
  if (!out || !lsx_pcmdsd_predictive_safe(p)) return 0;
  b=*out;
  if (b && b->owner!=p) return 0;
  n=predictive_snapshot_fixed(p);
  k=p->sdm7?lsx_sdm7_stream_checkpoint_bytes():lsx_sdm12_stream_checkpoint_bytes();
  a=lsx_rate_f64_checkpoint_required(p->source,b?b->source:NULL,NULL);
  c=lsx_rate_f64_checkpoint_required(p->interpolator,b?b->interpolator:NULL,NULL);
  if (n>byte_limit || k>byte_limit-n || a>byte_limit-n-k || c>byte_limit-n-k-a) return 0;
  if (!b) {b=lsx_dsd_calloc(1,n);if (!b) return 0;b->owner=p;*out=b;}
  b->valid=0;
  if (!lsx_rate_f64_save(p->source,&b->source) ||
      !lsx_rate_f64_save(p->interpolator,&b->interpolator) ||
      (p->sdm7 && !lsx_sdm7_stream_save(p->sdm7,&b->sdm7)) ||
      (p->sdm12 && !lsx_sdm12_stream_save(p->sdm12,&b->sdm12))) return 0;
  b->saved=*p;memcpy(b->ring,p->ring,2*p->profile->taps*sizeof(double));
  if (p->edge_pair) memcpy(b->ring+2*p->profile->taps,p->edge_pair,edge_pair_bytes(p));
  b->valid=1;
  return 1;
}
int lsx_pcmdsd_predictive_restore(lsx_pcmdsd *p,lsx_pcmdsd_predictive_checkpoint *b)
{
  if (!p || !b || !b->valid || b->owner!=p || !lsx_pcmdsd_predictive_safe(p) ||
      !lsx_rate_f64_restore_ready(p->source,b->source) ||
      !lsx_rate_f64_restore_ready(p->interpolator,b->interpolator)) return 0;
  *p=b->saved;memcpy(p->ring,b->ring,2*p->profile->taps*sizeof(double));
  if (p->edge_pair) memcpy(p->edge_pair,b->ring+2*p->profile->taps,edge_pair_bytes(p));
  lsx_rate_f64_restore(p->source,b->source);lsx_rate_f64_restore(p->interpolator,b->interpolator);
  if (p->sdm7) lsx_sdm7_stream_restore(p->sdm7,b->sdm7);
  if (p->sdm12) lsx_sdm12_stream_restore(p->sdm12,b->sdm12);
  b->valid=0;return 1;
}
/* The ordinary native-precision coordinator serializes complete lane
 * calls. Legacy effect flows and experimental concurrent lanes do not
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
