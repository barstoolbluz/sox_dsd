/* Private DSD capability and CLI preflight contract.  Not an installed ABI. */
#ifndef LSX_DSD_H
#define LSX_DSD_H
#ifndef LSX_EFF_FATAL
#define LSX_EFF_FATAL (-0x5D50)
#endif

#include "sox_ng.h"
#include "sox_dsd.h"
#include "dsd_f64.h"
#include <stdint.h>
#include <stdio.h>

typedef enum {
  LSX_DSD_NATIVE, LSX_PCM_AUDIO, LSX_DOP_TRANSPORT
} lsx_dsd_domain;

enum lsx_dsd_capability {
  LSX_DSD_READ_NATIVE = 1u << 0,
  LSX_DSD_WRITE_NATIVE = 1u << 1,
  LSX_DSD_RECONSTRUCT = 1u << 2,
  LSX_DSD_MODULATE = 1u << 3,
  LSX_DSD_DOP = 1u << 4
};

typedef struct {
  uint32_t hz;
  unsigned multiplier;
  char const *name;
  unsigned capabilities;
  char const *decode_mastering_id, *decode_wideband_id;
  char const *encode_mastering_id;
} lsx_dsd_rate;

typedef enum {LSX_DSD_MODE_LEGACY, LSX_DSD_MODE_AUTO, LSX_DSD_MODE_NATIVE} lsx_dsd_mode;
/* The unified decoder offers the former v1 mastering bank and wideband.
 * Encoder algorithm versions are independent of decoder profile names. */
typedef enum {LSX_DSD_PROFILE_MASTERING=0, LSX_DSD_PROFILE_WIDEBAND=1} lsx_dsd_decode;
/* Stable IDs shared by the rate descriptors, aliases and DSP profile rows. */
#define LSX_DSD_V3_DSD64_ID "encode.mastering.v3.dsd64"
#define LSX_DSD_V3_DSD128_ID "encode.mastering.v3.dsd128"
#define LSX_DSD_R5_DSD256_ID "encode.mastering.v4.dsd256"
#define LSX_DSD_V1_DSD256_ID "encode.mastering.v1.dsd256"
#define LSX_DSD_R15_DSD512_ID "encode.mastering.v3.dsd512"
#define LSX_DSD_V2_DSD512_ID "encode.mastering.v2.dsd512"
#define LSX_DSD_V2_DSD1024_ID "encode.mastering.v2.dsd1024"
/* Explicit non-default shapers: one registration per name/ID/native rate.
 * The profile's DSP data is separate; use the generated ID and rate there. */
#define LSX_DSD_ADDITIONAL_ENCODERS(X) \
  X(SDM12, "sdm12", "encode.sdm12.v1.dsd64", 2822400) \
  X(SDM10, "sdm10", "encode.sdm10.v1.dsd64", 2822400) \
  X(SDM7, "sdm7", "encode.sdm7.v1.dsd64", 2822400) \
  X(SDM1024, "sdm1024", "encode.sdm1024.v1.dsd1024", 45158400) \
  X(V1_DSD256, LSX_DSD_V1_DSD256_ID, LSX_DSD_V1_DSD256_ID, 11289600) \
  X(V2_DSD512, LSX_DSD_V2_DSD512_ID, LSX_DSD_V2_DSD512_ID, 22579200)
/* One row per alias for help and parsing, plus additional rate rows in
 * dsd.c for aliases that select more than one immutable profile. */
#define LSX_DSD_SDM8_NAME "sdm8"
#define LSX_DSD_BASE_ENCODERS(X) \
  X(MASTERING, "mastering", NULL, 0) \
  X(MASTERING, "default", NULL, 0) \
  X(SDM8, LSX_DSD_SDM8_NAME, LSX_DSD_V3_DSD64_ID, 2822400)
#define LSX_DSD_HELP_ROW(key, name, id, hz) name "|"
#define LSX_DSD_ENCODE_HELP LSX_DSD_BASE_ENCODERS(LSX_DSD_HELP_ROW) \
  LSX_DSD_ADDITIONAL_ENCODERS(LSX_DSD_HELP_ROW) "encode.<profile>.vN.dsdNNN"
#define LSX_ENCODE_ENUM(key, name, id, hz) LSX_DSD_ENCODE_##key,
typedef enum {LSX_DSD_ENCODE_MASTERING, LSX_DSD_ENCODE_SDM8,
  LSX_DSD_ADDITIONAL_ENCODERS(LSX_ENCODE_ENUM)
} lsx_dsd_encode;
#undef LSX_ENCODE_ENUM
#define LSX_ENCODE_DECL(key, name, id, hz) \
  extern const char lsx_dsd_encode_id_##key[]; \
  enum { LSX_DSD_ENCODE_HZ_##key = hz };
LSX_DSD_ADDITIONAL_ENCODERS(LSX_ENCODE_DECL)
#undef LSX_ENCODE_DECL
#define LSX_SDM10_CANDIDATE_ID "1b9154348dda83760c843df7a904b64f4b2f2c2a34e27343d88574f879da9641"
#define LSX_SDM7_DEFAULT_WORKERS 3u
#define LSX_SDM7_RELEASE_QUALIFICATION "pending-target-host-and-owner-acceptance"
#define LSX_SDM12_DEFAULT_WORKERS 3u
#define LSX_SDM12_RELEASE_QUALIFICATION "pending-target-host-and-owner-acceptance"
typedef enum {LSX_DSD_LEVEL_PRESERVE, LSX_DSD_LEVEL_SACD} lsx_dsd_level;
typedef enum {LSX_DSD_CLIP_WARN, LSX_DSD_CLIP_ERROR} lsx_dsd_clip;
typedef enum {LSX_DSD_HEADROOM_NONE, LSX_DSD_HEADROOM_FIXED,
              LSX_DSD_HEADROOM_AUTO} lsx_dsd_headroom;
typedef enum {LSX_DSD_BANDWIDTH_ADAPT, LSX_DSD_BANDWIDTH_STRICT} lsx_dsd_bandwidth;
typedef enum {LSX_DSD_REF_AUTO, LSX_DSD_REF_PCM, LSX_DSD_REF_DSD} lsx_dsd_reference;
typedef enum {LSX_DSD_COMBINE_SEQUENCE, LSX_DSD_COMBINE_CONCAT,
              LSX_DSD_COMBINE_MIX, LSX_DSD_COMBINE_MIX_POWER,
              LSX_DSD_COMBINE_MERGE, LSX_DSD_COMBINE_MULTIPLY} lsx_dsd_combine;

typedef struct {
  lsx_dsd_decode profile;
  lsx_dsd_encode encode; /* pcmdsd only; separate from decoder enum */
  unsigned sdm12_workers, sdm7_workers;
  lsx_dsd_level level;
  uint32_t rate_hz;
  lsx_dsd_reference reference;
  int profile_specified, level_specified, reference_specified;
  uint32_t pinned_native_hz; /* Exact decoder/encoder ID, or 0 for alias. */
  lsx_dsd_clip clip;
  lsx_dsd_headroom headroom;
  double headroom_db;     /* Positive attenuation, never PCM amplification. */
  lsx_dsd_bandwidth bandwidth;
} lsx_dsd_effect_options;

typedef struct {
  lsx_dsd_mode mode;
  lsx_dsd_decode decode;
  lsx_dsd_encode encode;
  unsigned sdm12_workers, sdm7_workers;
  int sdm12_workers_specified, sdm7_workers_specified;
  lsx_dsd_level level;
  lsx_dsd_clip clip;
  lsx_dsd_headroom headroom;
  double headroom_db;     /* Positive attenuation, never PCM amplification. */
  lsx_dsd_bandwidth bandwidth;
  int layout_loss_warn;
  int guarded;
  int normalizing;             /* --norm always inserts an automatic PCM gain. */
  int dither_disabled;
  int decode_specified, encode_specified, level_specified;
  /* Explicit profile IDs are tied to a native clock (unversioned decoder,
   * versioned encoder). Zero denotes a human-readable profile alias. */
  uint32_t decode_pinned_native_hz, encode_pinned_native_hz;
  char const *kernel_fir, *kernel_sdm;
} lsx_dsd_policy;

typedef struct {
  sox_signalinfo_t native_signal; /* Unmodified reader signal. */
  sox_encoding_t encoding;
  double input_volume;            /* Includes -v and replay-gain, pre-combiner. */
  int layout_known;
  int pcm64_reader_eligible; /* Checked actual opened handler and header. */
  unsigned pcm64_container_bits; /* Actual WAV header, not sox_precision(). */
  char const *pcm64_source_kind; /* Exact float, normalized integer, DSD bits. */
} lsx_dsd_input_spec;

typedef struct {
  char const *name;
  unsigned flags;                 /* Parsed effect handler flags, never start(). */
  double out_rate;                /* getopts hint, may be zero. */
  unsigned out_channels;          /* getopts hint, may be zero. */
  int native_permutation;         /* Verified private remix map. */
  unsigned native_map_count;
  unsigned native_map[64]; /* Zero-based, immutable after parsed getopts. */
  int dither_precision_one;       /* Query of getopts state, not start(). */
  int plain_fixed_gain;           /* Query of gain.c getopts-populated state. */
  double gain_factor;             /* Finite, source-ordered, never combined. */
  char const *sdm_filter_name;    /* Borrowed low-level -f option (nullable). */
  lsx_dsd_effect_options dsd;     /* Parsed and validated explicit options. */
} lsx_dsd_effect_spec;

typedef struct {
  lsx_dsd_policy policy;
  lsx_precision_policy precision;
  lsx_dsd_combine combine;
  size_t effect_chain_count; /* Entire CLI invocation, not just active chain. */
  lsx_dsd_input_spec const *inputs;
  size_t input_count;
  lsx_dsd_effect_spec const *effects;
  size_t effect_count;
  double requested_output_rate;   /* Zero if not supplied, no rounding. */
  unsigned requested_output_channels;
  /* PCM-only: handler-negotiated endpoint, separate from user requests.
   * Zero when no metadata-only output resolver has run. */
  double effective_pcm_output_rate;
  unsigned effective_pcm_output_channels;
  sox_encodinginfo_t requested_encoding;
  char const *output_path;
  char const *output_type;
  int output_native_capable;
  int output_pcm_capable;
  int output_dop_capable;
  int output_is_null;
  int output_pcm64_wav_capable; /* Identity of actual compiled WAV writer. */
  int output_native64_dsd_capable; /* DSF/DFF only, no WSD output. */
  int output_path_native_eligible; /* Static classification; not FD check. */
  const char *output_path_status;
  int output_wav_header_feasible; /* Rate/layout/encoding, not final extent. */
  const char *output_pcm64_issue; /* Why the writer takes no binary64, or NULL. */
  int arithmetic_compiled_capable;
  int output_has_explicit_encoding;
  sox_encoding_t fallback_encoding;
  unsigned fallback_bits;
} lsx_dsd_plan_spec;

typedef struct {
  double native_rate, effective_rate, volume, reference;
  unsigned channels;
  lsx_dsd_domain native_domain, effective_domain;
  int decoder_before_combiner;
  int volume_consumed_by_decoder;
  char const *decoder_id;
  double decoder_pass_hz, decoder_stop_hz, effective_bandwidth_hz;
  double decoder_gain;
  int pcm64_reader_eligible;
  char const *pcm64_source_kind;
  sox_encoding_t source_encoding; /* Opened input, independent of native64 capability. */
  unsigned source_precision; /* Input reader's PCM precision for legacy int32 facts. */
} lsx_dsd_plan_input;

typedef struct {
  char const *name;
  lsx_dsd_domain before, after;
  double rate_before, rate_after;
  unsigned channels_before, channels_after;
  int implicit;
  int input_index; /* -1 for chain nodes */
  double reference;
  int plain_fixed_gain;
  double gain_factor;
  int native_permutation; /* True only for proven pure user remix role map. */
  unsigned native_map_count;
  unsigned native_map[64];
} lsx_dsd_plan_step;

typedef struct {
  lsx_dsd_plan_input *inputs;
  lsx_dsd_plan_step *steps;
  size_t input_count, step_count, step_capacity;
  lsx_dsd_domain combiner_domain, output_domain;
  double combiner_rate, processing_rate, output_rate;
  unsigned combiner_channels, output_channels, output_bits;
  sox_encoding_t output_encoding;
  double decoder_pass_hz, decoder_stop_hz, decoder_intermediate_hz;
  double effective_bandwidth_hz, decoder_gain, dsd_amplitude_per_pcm_unit;
  double modulator_input_scale;
  uint32_t native_output_hz, encoder_native_hz;
  int input_decode_count, graph_decode_count, encode_count, dop_count;
  int trim_native_seek, layout_identity_preserved;
  int executable, needs_unimplemented_dsp;
  char const *unavailable_reason;
  char const *decoder_id, *encoder_id;
  char const *encoder_filter_name; /* Low-level SDM selection; not mastering. */
  /* Independent capability/route facts; native execution is disabled until
   * Phase 05 and separate owner release approval. No false 64-bit route. */
  lsx_precision_policy precision_requested;
  int precision_pcm_present, precision_graph_eligible;
  int precision_compiled_capable, precision_runner_available;
  int precision_refused, precision_has_dsd;
  const char *precision_reason, *precision_route, *precision_engine;
  const char *precision_endpoint_quantization;
  const char *precision_descriptor_status;
  int precision_header_feasible;
  int precision_graph;          /* needs the binary64 effects chain */
  int precision_graph_pairs;    /* ... with reference words, for DSD input */
  int precision_exact_identity; /* raw F64 words, no arithmetic or role reordering */
} lsx_dsd_plan;

/* Private rate x endpoint x operation authorization. P21 permits the
 * enumerated high-rate operations; unlisted operations remain unsupported.
 * Authorization does not certify software or physical-device compatibility. */
typedef enum { LSX_DSD_ENDPOINT_DSF, LSX_DSD_ENDPOINT_DFF,
               LSX_DSD_ENDPOINT_DOP, LSX_DSD_ENDPOINT_WSD } lsx_dsd_endpoint;
typedef enum { LSX_DSD_OPERATION_READ, LSX_DSD_OPERATION_WRITE,
               LSX_DSD_OPERATION_TRANSPORT } lsx_dsd_operation;
typedef enum { LSX_DSD_CAP_OK, LSX_DSD_CAP_UNQUALIFIED,
               LSX_DSD_CAP_UNSUPPORTED } lsx_dsd_cap_result;
/* Limits shared with the DSF and DSDIFF writers' pre-open validation. */
#define LSX_DSD_DSF_MAX_CHANNELS 6u
#define LSX_DSD_DFF_MAX_CHANNELS 1000u
lsx_dsd_cap_result lsx_dsd_capability_check(uint32_t native_hz,
    lsx_dsd_endpoint endpoint, lsx_dsd_operation operation);
const char *lsx_dsd_capability_description(uint32_t native_hz,
    lsx_dsd_endpoint endpoint, lsx_dsd_operation operation);
const char *lsx_dsd_endpoint_name(lsx_dsd_endpoint endpoint);
/* Arithmetic is meaningful for unsupported transports, but calculation is
 * NEVER permission to negotiate a transport. Zero/non-integral clocks fail. */
int lsx_dsd_dop_pcm_rate(uint32_t native_hz, uint32_t *pcm_hz);
/* Checked size/rounding for physical accounting without allocating media. */
int lsx_dsd_dsf_extent(uint64_t frames, unsigned channels,
    uint32_t block_size, uint64_t *payload_bytes);
int lsx_dsd_dff_extent(uint64_t frames, unsigned channels,
    uint64_t *payload_bytes, uint64_t *chunk_span);
#define LSX_DSD_DSF_HEADER_BYTES 92u
#define LSX_DSD_DSF_BLOCK_BYTES 4096u
#define LSX_DSD_DFF_CMPR_NAME "not compressed"
int lsx_dsd_output_file_extent(const char *kind, uint64_t frames,
    unsigned channels, int lsco, uint64_t *bytes);
uint64_t lsx_dsd_dff_header_bytes(unsigned channels, int lsco);

lsx_dsd_rate const *lsx_dsd_rate_find(uint64_t hz);
int lsx_dsd_rate_name_parse(char const *name, uint32_t *hz);
int lsx_dsd_integer_rate(double value, uint32_t *out);
int lsx_dsd_checked_interleaved(uint64_t frames, unsigned channels, uint64_t *out);
int lsx_dsd_count_convert(uint64_t frames, uint32_t input_hz, uint32_t output_hz, uint64_t *out);
/* Certified P06 front-end profiles. Private immutable metadata; P07 may
 * compose these with a separate final-rate adapter. Bank codes are immutable
 * internal identities, never user-selectable kernel implementations. */
typedef enum {LSX_DSD_BANK_MASTER64_256, LSX_DSD_BANK_MASTER128,
              LSX_DSD_BANK_WIDEBAND, LSX_DSD_BANK_MASTER112_256_1024,
              LSX_DSD_BANK_MASTER112_512} lsx_dsd_last_bank;
typedef struct {
  uint32_t native_hz, intermediate_hz;
  lsx_dsd_decode kind;
  double pass_hz, stop_hz;
  unsigned stages;
  lsx_dsd_last_bank last_bank;
  uint64_t delay_native_frames;
  char const *canonical_id; /* exact immutable bank identity, not requested alias */
} lsx_dsd_frontend_profile;
const lsx_dsd_frontend_profile *lsx_dsd_frontend_profile_find(
    uint32_t native_hz, lsx_dsd_decode profile);

int lsx_dsd_profile_edges(uint32_t native_hz, lsx_dsd_decode profile,
    double *pass, double *stop, double *intermediate);
double lsx_dsd_effective_bandwidth(double pass, double intermediate, double output);
int lsx_dsd_pcm_rate_supported(uint32_t hz);
char const *lsx_dsd_domain_name(lsx_dsd_domain domain);

int lsx_dsd_plan_build(lsx_dsd_plan_spec const *, lsx_dsd_plan *, char *error, size_t error_len);
void lsx_dsd_plan_free(lsx_dsd_plan *);
void lsx_dsd_precision_resolve(const lsx_dsd_plan_spec *, lsx_dsd_plan *);
void lsx_dsd_precision_json(FILE *, const lsx_dsd_plan *, lsx_precision_policy);
void lsx_dsd_plan_json(FILE *, lsx_dsd_plan_spec const *, lsx_dsd_plan const *);

/* Per-channel adapter owns its decoder only after start, since effects.c
 * copies the pre-start private struct to every channel before start(). */
typedef struct {
  lsx_dsd_effect_options options; /* Must remain first for P05 parser. */
  sox_dsd_decoder_t *decoder;
  unsigned paired_reference, lane;
  struct lsx_dsdpcm_reference *edge_reference;
  uint64_t graph_clips;
  double max_preclip;
} lsx_dsdpcm_private;
typedef struct {sox_sample_t reference,continued;} lsx_dsd_int32_pair;
void lsx_dsdpcm_enable_reference(sox_effect_t *);
const lsx_dsd_int32_pair *lsx_dsdpcm_reference_peek(sox_effect_t *,size_t);
int lsx_dsdpcm_reference_consume(sox_effect_t *,size_t);
int lsx_dsdpcm_reference_empty(sox_effect_t *);
int lsx_dsdpcm_start(sox_effect_t *);
int lsx_dsdpcm_flow(sox_effect_t *, const sox_sample_t *, sox_sample_t *,
    size_t *, size_t *);
int lsx_dsdpcm_drain(sox_effect_t *, sox_sample_t *, size_t *);
int lsx_dsdpcm_stop(sox_effect_t *);
/* Zero-spill reference lane (dsd_lane.c): dsdpcm as the lane source. */
void lsx_dsdpcm_enable_lane(sox_effect_t *);
/* All channel flows of a lane source on one decoder engine (dsd_f64_decode.h),
 * with a worker team if there is one; same words. NULL: the flows decode by
 * themselves. Frames are interleaved: in one decision per channel, out the
 * continued, then the reference words. ibuf NULL: drain. */
typedef struct lsx_dsdpcm_engine lsx_dsdpcm_engine;
lsx_dsdpcm_engine *lsx_dsdpcm_engine_create(sox_effect_t *flows, unsigned channels, size_t frames);
int lsx_dsdpcm_engine_flow(lsx_dsdpcm_engine *, const sox_sample_t *ibuf, sox_sample_t *obuf,
    size_t *in_frames, size_t *out_frames);
/* Before the flows are stopped. */
void lsx_dsdpcm_engine_destroy(lsx_dsdpcm_engine *);
/* 0: the graph behind the source needs the blocks of the flows themselves. */
void lsx_dsdpcm_engine_allow(int);
/* The worker team of the effects graph, made on the first call. */
struct lsx_dsd_team *lsx_dsd_graph_team(void);
void lsx_dsd_graph_team_end(void);
/* 1 once if the lane source ended before its stream did: the native frames of
 * the PCM that the graph took. */
int lsx_dsd_graph_stopped(uint64_t *native);
int lsx_dsdpcm_flow_lane(sox_effect_t *, const sox_sample_t *, sox_sample_t *,
    sox_sample_t *, size_t *, size_t *);
int lsx_dsdpcm_drain_lane(sox_effect_t *, sox_sample_t *, sox_sample_t *, size_t *);
void lsx_dsd_lane_open(sox_effects_chain_t *);
void lsx_dsd_lane_close(void);
int lsx_dsd_lane_is_open(sox_effects_chain_t const *);
int lsx_rate_flow_lane(sox_effect_t *, const sox_sample_t *, const sox_sample_t *,
    sox_sample_t *, sox_sample_t *, size_t *, size_t *);
int lsx_rate_drain_lane(sox_effect_t *, sox_sample_t *, sox_sample_t *, size_t *);
void lsx_pcmdsd_enable_lane(sox_effect_t *);
int lsx_biquad_settle(sox_effect_t const *, double *);
int lsx_dft_filter_reach(sox_effect_t const *, double *ahead, double *behind);
int lsx_dither_lane_local(sox_effect_t const *);
void lsx_dither_enable_lane(sox_effect_t *, unsigned);
void lsx_gain_enable_lane(sox_effect_t *, unsigned);
void lsx_vol_enable_lane(sox_effect_t *, unsigned);
void lsx_dcshift_enable_lane(sox_effect_t *, unsigned);
void lsx_echo_enable_lane(sox_effect_t *, unsigned);
/* The lane wrapper supplies complete 2N-channel interleaved frames.
 * A countdown through such frames visits the continued N words first. */
static inline int lsx_dsd_lane_count(unsigned n, size_t remaining)
{
  return !n || (remaining - 1) % (2 * (size_t)n) >= n;
}
int lsx_echo_lane_reach(sox_effect_t const *, double *);
int lsx_echos_lane_reach(sox_effect_t const *, double *);
int lsx_chorus_lane_reach(sox_effect_t const *, double *);
void lsx_compand_lane_clone(sox_effect_t *);
void lsx_compand_lane_release(sox_effect_t *);
int lsx_compand_settle(sox_effect_t const *, double *, double *);
int lsx_phaser_settle(sox_effect_t const *, double *);
int lsx_reverb_settle(sox_effect_t const *, double *);
int lsx_pcmdsd_flow_lane(sox_effect_t *, const sox_sample_t *, const sox_sample_t *,
    sox_sample_t *, size_t *, size_t *);
int lsx_pcmdsd_drain(sox_effect_t *, sox_sample_t *, size_t *);
const char *lsx_dsd_encode_id(lsx_dsd_encode, uint32_t);
const char *lsx_dsd_encode_name(lsx_dsd_encode);
const char *lsx_dsd_encode_rates(lsx_dsd_encode, char *, size_t);
void lsx_dsd_encode_usage(void);
int lsx_dsd_profile_parse(const char *name, int encode, int *profile, uint32_t *native_hz);
void lsx_dsd_effect_apply_policy(sox_effect_t *, const lsx_dsd_policy *);
/* P07 implements explicit reconstruction only; other composites remain future DSP. */
const sox_effect_handler_t *lsx_dsdpcm_effect_fn(void);
const sox_effect_handler_t *lsx_pcmdsd_effect_fn(void);
const sox_effect_handler_t *lsx_dsdstat_effect_fn(void);
int lsx_dsdstat_getopts(sox_effect_t *,int,char **);
int lsx_dsdstat_start(sox_effect_t *);
int lsx_dsdstat_flow(sox_effect_t *,const sox_sample_t *,sox_sample_t *,size_t *,size_t *);
int lsx_dsdstat_stop(sox_effect_t *);
lsx_dsd_effect_options lsx_dsd_effect_get_options(sox_effect_t const *effect);
int lsx_dither_explicit_one_bit(sox_effect_t const *effect);
char const *lsx_sdm_effect_filter_name(sox_effect_t const *effect);
int lsx_sdm_filter_valid_for_rate(char const *filter_name, uint32_t rate);
char const *lsx_sdm_filter_selected_name(char const *filter_name, uint32_t rate);

#endif
