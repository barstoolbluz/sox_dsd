/* P10 private composite PCM-to-DSD interface. Not an installed ABI.
 * A release create requires a qualified immutable profile. Only the named
 * test/qualification API admits candidate coefficients or calibration mode;
 * neither has a CLI switch or an experimental production alias. */
#ifndef LSX_PCMDSD_H
#define LSX_PCMDSD_H
#include "dsd.h"
#include "rate_internal.h"
#include "sdm.h"
#include "dsd_sdm256.h"
#include "dsd_sdm512.h"
#include "dsd_sdm1024.h"

typedef struct lsx_pcmdsd lsx_pcmdsd;
typedef struct {
  const char *id;
  uint32_t native_hz, working_hz;
  double pass_hz, stop_hz;
  const double *prefilter;
  size_t taps;
  const double *bounds;
  int qualified;
  const char *certificate_sha256;
  /* 2.0.0: nonzero selects the certified switched-resonator modulator for
   * this clock instead of the legacy SDM; bounds is then NULL. */
  int resonator;
  int sdm12;
  int development_selectable; /* explicit owner admission, not release qualification */
  int sdm10;
  int sdm7;
  int sdm256_r5;
  int sdm1024; /* selected SDM-8; binary64 only */
  int sdm512_r15;
} lsx_pcmdsd_profile;

typedef enum {
  LSX_PCMDSD_NO_ERROR, LSX_PCMDSD_INPUT_NONFINITE, LSX_PCMDSD_INTERPOLATION_OVERLOAD,
  LSX_PCMDSD_STATE_NONFINITE, LSX_PCMDSD_STATE_BOUND, LSX_PCMDSD_STREAM_ERROR,
  LSX_PCMDSD_SDM12_FAILURE, LSX_PCMDSD_SDM10_FAILURE, LSX_PCMDSD_SDM7_FAILURE, LSX_PCMDSD_SDM256_FAILURE, LSX_PCMDSD_SDM1024_FAILURE, LSX_PCMDSD_SDM512_FAILURE
} lsx_pcmdsd_failure;
typedef struct {
  uint64_t input_frames, committed_frames, first_bad_frame, clipped_native_samples;
  unsigned channel, coordinate;
  /* minimum_attenuation_db is a lower bound from the FIRST overloading
   * sample; fail-fast processing cannot know the maximum of the remainder.
   * A retry with exactly this attenuation is not guaranteed to succeed. */
  double peak, failure_value, minimum_attenuation_db, effective_pass_hz;
  double applied_headroom_db;
  /* Selected only for the CLI warn-and-clip path; zero means strict/no clip. */
  double clip_ceiling_applied;
  lsx_pcmdsd_failure failure;
  sdm_normal_monitor_t monitor;
  /* Certified resonator recovery-mode counters; zero for the legacy SDM. */
  uint64_t recovery_entries, recovery_steps;
  unsigned sdm12_workers_requested, sdm12_workers_min, sdm12_workers_max;
  uint64_t sdm12_worker_calls;
  int sdm12_status;
  uint64_t sdm10_guard_interventions;
  int sdm10_status;
  unsigned sdm7_workers_requested, sdm7_workers_min, sdm7_workers_max;
  uint64_t sdm7_worker_calls;
  int sdm7_status;
  int sdm256_status;
  unsigned sdm1024_status;
  int sdm512_status;
  unsigned sdm512_failed_depth;
} lsx_pcmdsd_report;

/* Private diagnostic observer, optional and never enabled by production routing.
 * Observations are read-only and grouped by actual stream stage. A callback
 * must not call back into the encoder or alter samples. */
typedef enum {
  LSX_PCMDSD_STAGE_SOURCE, LSX_PCMDSD_STAGE_R,
  LSX_PCMDSD_STAGE_PREFILTER, LSX_PCMDSD_STAGE_NATIVE,
  LSX_PCMDSD_STAGE_SCALED, LSX_PCMDSD_STAGE_COUNT
} lsx_pcmdsd_stage;
typedef void (*lsx_pcmdsd_stage_observer)(void *opaque, lsx_pcmdsd_stage,
    const double *samples, size_t frames);
void lsx_pcmdsd_observe(lsx_pcmdsd *, lsx_pcmdsd_stage_observer, void *opaque);
/* A separate opt-in probe for exact post-clip words; keeps the existing
 * stage-observer count and P10 audit protocol unchanged. */
typedef void (*lsx_pcmdsd_admission_observer)(void *opaque,
    const double *samples, size_t frames);
void lsx_pcmdsd_observe_admitted(lsx_pcmdsd *,
    lsx_pcmdsd_admission_observer, void *opaque);
/* Effect-only controls. Core qualification callers retain strict overload
 * refusal and exact unmodified modulation unless they opt in. */
double lsx_pcmdsd_warn_clip_ceiling(uint32_t native_hz);
double lsx_pcmdsd_profile_clip_ceiling(const lsx_pcmdsd_profile *);
double lsx_pcmdsd_default_warn_gain(uint32_t native_hz);
void lsx_pcmdsd_set_clip(lsx_pcmdsd *, int warn_and_clip);
void lsx_pcmdsd_set_gain(lsx_pcmdsd *, double attenuation);
void lsx_pcmdsd_set_peak_scan(lsx_pcmdsd *);
/* Read-only per-context selection, used by P11 regression tests. */
const char *lsx_pcmdsd_kernel_name(const lsx_pcmdsd *);
const lsx_pcmdsd_profile *lsx_pcmdsd_profile_of(const lsx_pcmdsd *);
double lsx_pcmdsd_reference_scale(const lsx_pcmdsd *);

const lsx_pcmdsd_profile *lsx_pcmdsd_profile_find(uint32_t);
const lsx_pcmdsd_profile *lsx_pcmdsd_f64_profile_find(uint32_t);
/* Private exact-ID lookup for unqualified candidate instrumentation. */
const lsx_pcmdsd_profile *lsx_pcmdsd_profile_find_id(uint32_t, const char *);
int lsx_pcmdsd_profile_selectable(const lsx_pcmdsd_profile *);
int lsx_pcmdsd_qualified(uint32_t);
/* channels is the concurrent effect-flow group size; zero denotes the
 * serial binary64 coordinator, which reuses the entire permitted core set. */
sox_dsd_status_t lsx_pcmdsd_create_profile(uint32_t source_hz,
    const lsx_pcmdsd_profile *,double reference_scale,unsigned channel,
    unsigned channels,unsigned workers,lsx_pcmdsd **);
/* Strict64 coordinator: retain offered suffix on backpressure. */
sox_dsd_status_t lsx_pcmdsd_create_profile_paced(uint32_t source_hz,
    const lsx_pcmdsd_profile *,double reference_scale,unsigned channel,
    unsigned channels,unsigned workers,lsx_pcmdsd **);
/* Job-local pristine SRC sharing; controller and mutable DSP state independent. */
sox_dsd_status_t lsx_pcmdsd_create_profile_paced_sibling(uint32_t source_hz,
    const lsx_pcmdsd_profile *profile,double scale,unsigned channel,
    unsigned channels,unsigned workers,const lsx_pcmdsd *donor,lsx_pcmdsd **out);

/* Paired finite pipeline, every profile. Both values share the count
 * clock; the reference supplies AUTO peak scanning and the unchanged SRC
 * words; the continued word differs only within literal filter reach. */
sox_dsd_status_t lsx_pcmdsd_create_profile_pair(uint32_t source_hz,
    const lsx_pcmdsd_profile *,double,unsigned,unsigned,unsigned,unsigned,
    const lsx_pcmdsd *,lsx_pcmdsd **);
sox_dsd_status_t lsx_pcmdsd_process_pair(lsx_pcmdsd *,const lsx_rate_pair *,size_t *,
    sox_sample_t *,size_t *);
sox_dsd_status_t lsx_pcmdsd_pump_packed_pair(lsx_pcmdsd *,const lsx_rate_pair *,size_t *,
    uint8_t *,size_t *,int);
sox_dsd_status_t lsx_pcmdsd_sdm1024_pair_pump_pair(lsx_pcmdsd *,lsx_pcmdsd *,
    const lsx_rate_pair *,const lsx_rate_pair *,size_t *,sox_sample_t *,sox_sample_t *,size_t *,int);
sox_dsd_status_t lsx_pcmdsd_sdm1024_pair_pump_packed_pair(lsx_pcmdsd *,lsx_pcmdsd *,
    const lsx_rate_pair *,const lsx_rate_pair *,size_t *,uint8_t *,size_t *,int);

/* Report the actual speculative-worker shortfall once at route teardown. */
void lsx_pcmdsd_warn_workers(const lsx_pcmdsd *);
void lsx_pcmdsd_warn_sdm10(const lsx_pcmdsd *);
sox_dsd_status_t lsx_pcmdsd_create(uint32_t input_hz, uint32_t native_hz,
    double reference_scale, unsigned channel, lsx_pcmdsd **);
/* Calibration is explicit: NULL bounds means training WITHOUT finite guard
 * certification. Qualification passes frozen positive bounds. The optional
 * exact-rate SDM is a measurement control; it cannot alter the production ID. */
sox_dsd_status_t lsx_pcmdsd_candidate_create(uint32_t input_hz, uint32_t native_hz,
    double reference_scale, unsigned channel, const sdm_profile_t *control,
    const double bounds[8], lsx_pcmdsd **);
sox_dsd_status_t lsx_pcmdsd_process(lsx_pcmdsd *, const double *, size_t *,
    sox_sample_t *, size_t *);
sox_dsd_status_t lsx_pcmdsd_finish(lsx_pcmdsd *, sox_sample_t *, size_t *);
sox_dsd_status_t lsx_pcmdsd_report_get(const lsx_pcmdsd *, lsx_pcmdsd_report *);
/* Diagnostic continuation snapshot. Pointers are cleared; the test harness
 * reconstructs opaque SRC/FIR history by deterministic replay, not reset. */
sox_dsd_status_t lsx_pcmdsd_state_get(const lsx_pcmdsd *, sdm_normal_t *);
/* W6A independent inline-state stereo batch. Quiescent save/restore only. */
typedef struct lsx_pcmdsd_fast_checkpoint lsx_pcmdsd_fast_checkpoint;
int lsx_pcmdsd_fast_batch_supported(const lsx_pcmdsd *);
int lsx_pcmdsd_fast_save(const lsx_pcmdsd *,lsx_pcmdsd_fast_checkpoint **,
    const lsx_pcmdsd_fast_checkpoint *,size_t byte_limit);
int lsx_pcmdsd_fast_restore(lsx_pcmdsd *,lsx_pcmdsd_fast_checkpoint *);
size_t lsx_pcmdsd_fast_checkpoint_bytes(const lsx_pcmdsd_fast_checkpoint *);
size_t lsx_pcmdsd_fast_state_get(const lsx_pcmdsd *,void *,size_t);
void lsx_pcmdsd_fast_checkpoint_destroy(lsx_pcmdsd_fast_checkpoint *);
/* Private W6A quiescent predictive rollback: independent FIFO anchor,
 * caller-supplied allocation ceiling, no live worker pool. */
typedef struct lsx_pcmdsd_predictive_checkpoint lsx_pcmdsd_predictive_checkpoint;
int lsx_pcmdsd_predictive_safe(const lsx_pcmdsd *);
int lsx_pcmdsd_predictive_save(const lsx_pcmdsd *,lsx_pcmdsd_predictive_checkpoint **,size_t);
int lsx_pcmdsd_predictive_restore(lsx_pcmdsd *,lsx_pcmdsd_predictive_checkpoint *);
size_t lsx_pcmdsd_predictive_checkpoint_bytes(const lsx_pcmdsd_predictive_checkpoint *);
void lsx_pcmdsd_predictive_checkpoint_destroy(lsx_pcmdsd_predictive_checkpoint *);
size_t lsx_pcmdsd_predictive_pending(const lsx_pcmdsd *);
/* Qualification-only observation of actual predictive numerical state. */
size_t lsx_pcmdsd_predictive_state_get(const lsx_pcmdsd *,void *,size_t);
int lsx_pcmdsd_predictive_may_plan(const lsx_pcmdsd *,size_t);
int lsx_pcmdsd_prepare_sdm12_pair(lsx_pcmdsd *,lsx_pcmdsd *);
int lsx_pcmdsd_sdm12_pair_ready(const lsx_pcmdsd *);
void lsx_pcmdsd_sdm12_pair_active(lsx_pcmdsd *,int);
void lsx_pcmdsd_destroy(lsx_pcmdsd *);
void lsx_pcmdsd_serial_handoff(lsx_pcmdsd *next,lsx_pcmdsd *previous);
/* R5 native diagnostic snapshot, not a public ABI. */
sox_dsd_status_t lsx_pcmdsd_r5_state_get(const lsx_pcmdsd *,lsx_r5_state *);
/* Private common-prefix two-channel native binary64 pump, max 512 frames. */
int lsx_pcmdsd_sdm1024_pair_supported(const lsx_pcmdsd *, const lsx_pcmdsd *);
sox_dsd_status_t lsx_pcmdsd_sdm1024_pair_pump(lsx_pcmdsd *,lsx_pcmdsd *,
    const double *,const double *,size_t *,sox_sample_t *,sox_sample_t *,size_t *,int);
/* Private packed publication, MSB-first, no padding between subcalls.
 * Pair storage: two consecutive fixed 64-byte channel planes. */
int lsx_pcmdsd_packed_supported(const lsx_pcmdsd *);
sox_dsd_status_t lsx_pcmdsd_pump_packed(lsx_pcmdsd *,const double *,size_t *,
    uint8_t *,size_t *,int);
sox_dsd_status_t lsx_pcmdsd_sdm1024_pair_pump_packed(lsx_pcmdsd *,lsx_pcmdsd *,
    const double *,const double *,size_t *,uint8_t *,size_t *,int);
sox_dsd_status_t lsx_pcmdsd_sdm1024_state_get(const lsx_pcmdsd *,lsx_sdm1024_state *);
int lsx_pcmdsd_f64_profile_supported(const lsx_pcmdsd_profile *);
/* Modulation primitive used by the pipeline and envelope/fault unit tests.
 * Failure latches. No output from the failed call is committed. */
sox_dsd_status_t lsx_pcmdsd_modulate(lsx_pcmdsd *, const double *,
    sox_sample_t *, size_t);

typedef struct {
  lsx_dsd_effect_options options; /* parser prefix; owns nothing */
  lsx_pcmdsd *encoder;           /* allocated after channel cloning */
  sox_effect_t *reference_source; /* adjacent decoder flow array, borrowed */
  /* DSD zero-spill lane (dsd_lane.c): the reference words arrive with the
   * graph words; lsx_pcmdsd_flow_lane offers them for one flow call. */
  unsigned lane;
  lsx_dsd_int32_pair *lane_pairs;
  size_t lane_cap, lane_n, lane_pos;
  double resolved_reference;
  double applied_gain;
  FILE *scan_file;              /* AUTO: PCM-rate disk spool, bounded RAM. */
  sox_sample_t replay[256];
  size_t replay_pos, replay_size;
  /* Source frames admitted in scan or ordinary limited flow; replay does
   * not spend the allowance a second time. Zero limit means exempt. */
  uint64_t scan_frames, replay_read, legacy_frame_limit;
  int scan_started, replay_eof, scan_failed;
  uint64_t memory_file_bytes;
} lsx_pcmdsd_private;
int lsx_pcmdsd_start(sox_effect_t *);
/* Test driver only: same wrapper, but explicit unqualified candidate create. */
int lsx_pcmdsd_candidate_start(sox_effect_t *);
int lsx_pcmdsd_flow(sox_effect_t *, const sox_sample_t *, sox_sample_t *, size_t *, size_t *);
int lsx_pcmdsd_drain(sox_effect_t *, sox_sample_t *, size_t *);
int lsx_pcmdsd_stop(sox_effect_t *);
void lsx_pcmdsd_set_reference(sox_effect_t *, double);
#endif
