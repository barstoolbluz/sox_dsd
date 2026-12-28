/* DSD exact-rate descriptors and explicit effect-option frontends (P05).
 * Scalar reconstruction and composite modulation are separate later phases.
 */
#include "sox_i.h"
#include "dsd.h"
#include "pcmdsd.h"
#include <math.h>
#include <errno.h>
#include <limits.h>

#define CAPS_QUALIFIED (LSX_DSD_READ_NATIVE | LSX_DSD_WRITE_NATIVE | LSX_DSD_RECONSTRUCT | LSX_DSD_MODULATE | LSX_DSD_DOP)
static lsx_dsd_rate const dsd_rates[] = {
  {2822400, 64, "DSD64", CAPS_QUALIFIED,
   "decode.mastering.dsd64", "decode.wideband.dsd64", LSX_DSD_V3_DSD64_ID},
  {5644800, 128, "DSD128", CAPS_QUALIFIED,
   "decode.mastering.dsd128", "decode.wideband.dsd128", LSX_DSD_V3_DSD128_ID},
  {11289600, 256, "DSD256", CAPS_QUALIFIED,
   "decode.mastering.dsd256", "decode.wideband.dsd256", LSX_DSD_R5_DSD256_ID},
  {22579200, 512, "DSD512", CAPS_QUALIFIED,
   "decode.mastering.dsd512", "decode.wideband.dsd512", LSX_DSD_R15_DSD512_ID},
  {45158400, 1024, "DSD1024", CAPS_QUALIFIED,
   "decode.mastering.dsd1024", "decode.wideband.dsd1024", LSX_DSD_V2_DSD1024_ID}
};

/* P21: the operator declared the evidence satisfied and opened all twelve
 * high-rate rows on 2026-10-23. The closed-row table that previously stood
 * here is gone because it held no rows. To re-close one, reinstate a table
 * of {rate, endpoint, operation, LSX_DSD_CAP_UNQUALIFIED} and consult it
 * first in lsx_dsd_capability_check(); authorization stays explicit and
 * table-driven rather than a size check. */

const char *lsx_dsd_endpoint_name(lsx_dsd_endpoint endpoint)
{
  switch (endpoint) {
    case LSX_DSD_ENDPOINT_DSF: return "DSF";
    case LSX_DSD_ENDPOINT_DFF: return "DSDIFF";
    case LSX_DSD_ENDPOINT_DOP: return "DoP";
    case LSX_DSD_ENDPOINT_WSD: return "WSD";
    default: return "unknown DSD endpoint";
  }
}

lsx_dsd_cap_result lsx_dsd_capability_check(uint32_t native_hz,
    lsx_dsd_endpoint endpoint, lsx_dsd_operation operation)
{
  const lsx_dsd_rate *r;
  unsigned bit;
  if (endpoint<LSX_DSD_ENDPOINT_DSF || endpoint>LSX_DSD_ENDPOINT_WSD ||
      operation<LSX_DSD_OPERATION_READ || operation>LSX_DSD_OPERATION_TRANSPORT ||
      (endpoint==LSX_DSD_ENDPOINT_DOP && operation!=LSX_DSD_OPERATION_TRANSPORT) ||
      (endpoint!=LSX_DSD_ENDPOINT_DOP && operation==LSX_DSD_OPERATION_TRANSPORT) ||
      (endpoint==LSX_DSD_ENDPOINT_WSD && operation==LSX_DSD_OPERATION_WRITE) ||
      !native_hz || native_hz>45158400u)
    return LSX_DSD_CAP_UNSUPPORTED;
  r=lsx_dsd_rate_find(native_hz);
  if (operation==LSX_DSD_OPERATION_READ) {
    /* Retain the inherited nonstandard low-rate file-label policy, but do
     * not accidentally authorize arbitrary clocks in the P21 high range. */
    return (native_hz<=11289600u ||
        (r && (r->capabilities & LSX_DSD_READ_NATIVE))) ?
        LSX_DSD_CAP_OK : LSX_DSD_CAP_UNSUPPORTED;
  }
  bit=operation==LSX_DSD_OPERATION_TRANSPORT?LSX_DSD_DOP:LSX_DSD_WRITE_NATIVE;
  return r && (r->capabilities & bit)?LSX_DSD_CAP_OK:LSX_DSD_CAP_UNSUPPORTED;
}

const char *lsx_dsd_capability_description(uint32_t native_hz,
    lsx_dsd_endpoint endpoint, lsx_dsd_operation operation)
{
  lsx_dsd_cap_result r=lsx_dsd_capability_check(native_hz,endpoint,operation);
  if (r==LSX_DSD_CAP_UNQUALIFIED)
    return "DSD rate, endpoint or operation is not authorized";
  if (r==LSX_DSD_CAP_UNSUPPORTED)
    return "DSD rate, format or operation not supported";
  return "available";
}

int lsx_dsd_dop_pcm_rate(uint32_t native_hz, uint32_t *pcm_hz)
{
  if (!pcm_hz || !native_hz || native_hz%16u) return 0;
  *pcm_hz=native_hz/16u;
  return 1;
}

int lsx_dsd_dsf_extent(uint64_t frames, unsigned channels,
    uint32_t block_size, uint64_t *payload_bytes)
{
  uint64_t bits_per_block, blocks, per_block;
  if (!channels || !block_size || !payload_bytes) return 0;
  bits_per_block=(uint64_t)block_size*8u;
  blocks=frames/bits_per_block + (frames%bits_per_block!=0);
  per_block=(uint64_t)block_size*channels;
  if (blocks > UINT64_MAX/per_block) return 0;
  *payload_bytes=blocks*per_block;
  return 1;
}

int lsx_dsd_dff_extent(uint64_t frames, unsigned channels,
    uint64_t *payload_bytes, uint64_t *chunk_span)
{
  uint64_t bytes_per_channel, bytes;
  if (!channels || !payload_bytes || !chunk_span) return 0;
  bytes_per_channel=frames/8u+(frames%8u!=0);
  if (bytes_per_channel>UINT64_MAX/channels) return 0;
  bytes=bytes_per_channel*channels;
  if (bytes>UINT64_MAX-12u-(bytes&1u)) return 0;
  *payload_bytes=bytes;
  *chunk_span=12u+bytes+(bytes&1u);
  return 1;
}

/* The DFF header includes FRM8/type, FVER, PROP/type, FS, CHNL,
 * optional LSCO, CMPR (with even-byte pad), and the DSD chunk header. */
uint64_t lsx_dsd_dff_header_bytes(unsigned channels, int lsco)
{
  uint64_t cmpr=4+1+sizeof(LSX_DSD_DFF_CMPR_NAME)-1;
  return 16+16+12+4+16+12+2+4*(uint64_t)channels+
      (lsco?14:0)+12+cmpr+(cmpr&1u)+12;
}

int lsx_dsd_output_file_extent(const char *kind,uint64_t frames,
    unsigned channels,int lsco,uint64_t *bytes)
{
  uint64_t payload,span,header;
  if (!kind || !bytes || !channels || frames>UINT64_MAX/channels) return 0;
  if (!strcmp(kind,"dsf")) {
    if (channels>LSX_DSD_DSF_MAX_CHANNELS ||
        !lsx_dsd_dsf_extent(frames,channels,LSX_DSD_DSF_BLOCK_BYTES,&payload))
      return 0;
    header=LSX_DSD_DSF_HEADER_BYTES;
  } else if (!strcmp(kind,"dff")) {
    if (channels>LSX_DSD_DFF_MAX_CHANNELS ||
        !lsx_dsd_dff_extent(frames,channels,&payload,&span) ||
        payload>UINT64_MAX/8u) return 0;
    header=lsx_dsd_dff_header_bytes(channels,lsco);
    payload=span-12; /* includes the external even-byte pad */
  } else return 0;
  if (payload>(uint64_t)INT64_MAX-header) return 0;
  *bytes=header+payload;
  return 1;
}

lsx_dsd_rate const *lsx_dsd_rate_find(uint64_t hz)
{
  size_t i;
  for (i = 0; i < sizeof(dsd_rates)/sizeof(dsd_rates[0]); ++i)
    if (dsd_rates[i].hz == hz) return &dsd_rates[i];
  return NULL;
}

int lsx_dsd_rate_name_parse(char const *name, uint32_t *hz)
{
  size_t i;
  if (!name || !hz) return 0;
  for (i=0;i<sizeof(dsd_rates)/sizeof(dsd_rates[0]);i++)
    if (!lsx_strcasecmp(name,dsd_rates[i].name)) {
      *hz=dsd_rates[i].hz;
      return 1;
    }
  return 0;
}

int lsx_dsd_integer_rate(double value, uint32_t *out)
{
  if (!out || !isfinite(value) || value <= 0 || value > UINT32_MAX || floor(value) != value)
    return 0;
  *out = (uint32_t)value;
  return 1;
}

int lsx_dsd_checked_interleaved(uint64_t frames, unsigned channels, uint64_t *out)
{
  if (!out || !channels || frames > UINT64_MAX / channels) return 0;
  *out = frames * channels;
  return 1;
}

/* Rounding is exact even at UINT64_MAX: quotient/remainder, no double path. */
int lsx_dsd_count_convert(uint64_t frames, uint32_t input_hz,
    uint32_t output_hz, uint64_t *out)
{
  uint64_t q, r, scaled, fractional;
  if (!out || !input_hz || !output_hz) return 0;
  q = frames / input_hz;
  r = frames % input_hz;
  if (q > UINT64_MAX / output_hz) return 0;
  scaled = q * output_hz;
  /* Two uint32_t operands fit within uint64_t; use a quotient and remainder
   * to avoid an overflow when rounding a 64-bit product upward. */
  fractional = (r * output_hz) / input_hz;
  if ((r * output_hz) % input_hz >= ((uint64_t)input_hz + 1) / 2)
    ++fractional;
  if (fractional > UINT64_MAX - scaled) return 0;
  *out = scaled + fractional;
  return 1;
}

/* P06 coefficient banks are bound to immutable rate/profile choices.
 * These values are derived from the actual emitted bank lengths in the
 * separate P06 coefficient manifest, not the earlier feasibility probe. */
static const lsx_dsd_frontend_profile dsd_frontends[] = {
  { 2822400,  88200, LSX_DSD_PROFILE_MASTERING,  20000,  40000, 5, LSX_DSD_BANK_MASTER64_256, 1348, "decode.mastering.dsd64"},
  { 5644800, 176400, LSX_DSD_PROFILE_MASTERING,  30000,  60000, 5, LSX_DSD_BANK_MASTER128, 1636, "decode.mastering.dsd128"},
  {11289600, 352800, LSX_DSD_PROFILE_MASTERING,  60000, 100000, 5, LSX_DSD_BANK_MASTER112_256_1024, 2244, "decode.mastering.dsd256"},
  { 2822400,  88200, LSX_DSD_PROFILE_WIDEBAND,  35280,  44100, 5, LSX_DSD_BANK_WIDEBAND, 2468, "decode.wideband.dsd64"},
  { 5644800, 176400, LSX_DSD_PROFILE_WIDEBAND,  70560,  88200, 5, LSX_DSD_BANK_WIDEBAND, 2468, "decode.wideband.dsd128"},
  {11289600, 352800, LSX_DSD_PROFILE_WIDEBAND, 141120, 176400, 5, LSX_DSD_BANK_WIDEBAND, 2468, "decode.wideband.dsd256"},
  /* AM1: 1.1.2 replacement mastering banks and clocks at DSD256+.
   * DSD64/128 and all wideband profiles retain their earlier coefficients. */
  {22579200, 352800, LSX_DSD_PROFILE_MASTERING,  88200, 148200, 6, LSX_DSD_BANK_MASTER112_512, 3300, "decode.mastering.dsd512"},
  {45158400, 705600, LSX_DSD_PROFILE_MASTERING, 120000, 200000, 6, LSX_DSD_BANK_MASTER112_256_1024, 4516, "decode.mastering.dsd1024"},
  {22579200, 705600, LSX_DSD_PROFILE_WIDEBAND, 282240, 352800, 5, LSX_DSD_BANK_WIDEBAND, 2468, "decode.wideband.dsd512"},
  {45158400,1411200, LSX_DSD_PROFILE_WIDEBAND, 564480, 705600, 5, LSX_DSD_BANK_WIDEBAND, 2468, "decode.wideband.dsd1024"},

};

const lsx_dsd_frontend_profile *lsx_dsd_frontend_profile_find(
    uint32_t rate, lsx_dsd_decode profile)
{
  size_t i;
  for (i = 0; i < sizeof(dsd_frontends)/sizeof(dsd_frontends[0]); ++i)
    if (dsd_frontends[i].native_hz == rate && dsd_frontends[i].kind == profile)
      return &dsd_frontends[i];
  return NULL;
}

int lsx_dsd_profile_edges(uint32_t rate, lsx_dsd_decode profile,
    double *pass, double *stop, double *intermediate)
{
  const lsx_dsd_frontend_profile *desc;
  if (!pass || !stop || !intermediate) return 0;
  desc = lsx_dsd_frontend_profile_find(rate, profile);
  if (!desc) return 0;
  *pass = desc->pass_hz;
  *stop = desc->stop_hz;
  *intermediate = desc->intermediate_hz;
  return 1;
}

double lsx_dsd_effective_bandwidth(double pass, double intermediate, double output)
{
  if (intermediate == output) return pass;
  return fmin(pass, .475 * fmin(intermediate, output));
}

int lsx_dsd_pcm_rate_supported(uint32_t hz)
{
  /* P21: 1411200 added. decode.wideband.dsd1024 declares a 1411200 Hz
   * intermediate, so without it that profile could never initialize and
   * wideband decode at DSD1024 failed with BAD_ARGUMENT no matter what
   * output rate was asked for. The list has never been strictly paired
   * across the 44.1 and 48 kHz families; 705600 already has no 768000. */
  static uint32_t const rates[] = {
    44100,48000,88200,96000,176400,192000,352800,384000,705600,1411200
  };
  size_t i;
  for (i=0; i<sizeof(rates)/sizeof(rates[0]); ++i)
    if (hz == rates[i]) return 1;
  return 0;
}

char const *lsx_dsd_domain_name(lsx_dsd_domain d)
{
  switch(d) {
    case LSX_DSD_NATIVE: return "DSD_NATIVE";
    case LSX_PCM_AUDIO: return "PCM_AUDIO";
    case LSX_DOP_TRANSPORT: return "DOP_TRANSPORT";
    default: return "INVALID";
  }
}

/* Per-rate aliases follow the default descriptors. SDM8 stays bound to
 * v3 even if those defaults later change; other exact IDs are registered
 * in LSX_DSD_ADDITIONAL_ENCODERS. */
#define LSX_ENCODE_DEFINE(key, name, id, hz) const char lsx_dsd_encode_id_##key[] = id;
LSX_DSD_ADDITIONAL_ENCODERS(LSX_ENCODE_DEFINE)
#undef LSX_ENCODE_DEFINE
static const struct {
  lsx_dsd_encode kind;
  const char *name, *id;
  uint32_t hz;
} encode_names[] = {
#define LSX_BASE_ROW(key, name, id, hz) {LSX_DSD_ENCODE_##key,name,id,hz},
  LSX_DSD_BASE_ENCODERS(LSX_BASE_ROW)
#undef LSX_BASE_ROW
  {LSX_DSD_ENCODE_SDM8,LSX_DSD_SDM8_NAME,LSX_DSD_V3_DSD128_ID,5644800},
#define LSX_ENCODE_ROW(key, name, id, hz) \
  {LSX_DSD_ENCODE_##key,name,lsx_dsd_encode_id_##key,LSX_DSD_ENCODE_HZ_##key},
  LSX_DSD_ADDITIONAL_ENCODERS(LSX_ENCODE_ROW)
#undef LSX_ENCODE_ROW
};
const char *lsx_dsd_encode_id(lsx_dsd_encode kind,uint32_t hz)
{
  size_t i; const lsx_dsd_rate *r=lsx_dsd_rate_find(hz);
  if (!r) return NULL;
  for (i=0;i<array_length(encode_names);++i)
    if (encode_names[i].kind==kind && (!encode_names[i].hz || hz==encode_names[i].hz))
      return encode_names[i].id?encode_names[i].id:r->encode_mastering_id;
  return NULL;
}
const char *lsx_dsd_encode_name(lsx_dsd_encode kind)
{
  size_t i;for (i=0;i<array_length(encode_names);++i)
    if (encode_names[i].kind==kind) return encode_names[i].name;
  return "unknown";
}
static void append_choice(char *buf,size_t size,const char *choice)
{
  size_t used=strlen(buf);
  snprintf(buf+used,size-used,"%s%s",used?", ":"",choice);
}
const char *lsx_dsd_encode_rates(lsx_dsd_encode kind,char *buf,size_t size)
{
  size_t i; if (!size) return "none";
  buf[0]=0;
  for (i=0;i<array_length(dsd_rates);++i)
    if (lsx_dsd_encode_id(kind,dsd_rates[i].hz)) append_choice(buf,size,dsd_rates[i].name);
  return *buf?buf:"none";
}
void lsx_dsd_encode_usage(void)
{
  char choices[2048]=""; size_t i,j;
  for (i=0;i<array_length(encode_names);++i) {
    for (j=0;j<i;++j) if (!strcmp(encode_names[i].name,encode_names[j].name)) break;
    if (j==i) append_choice(choices,sizeof(choices),encode_names[i].name);
  }
  for (i=0;i<array_length(dsd_rates);++i)
    append_choice(choices,sizeof(choices),dsd_rates[i].encode_mastering_id);
  for (i=0;i<array_length(encode_names);++i) {
    const char *id=encode_names[i].id;
    if (!id || !strcmp(id,encode_names[i].name)) continue;
    for (j=0;j<array_length(dsd_rates);++j)
      if (!strcmp(id,dsd_rates[j].encode_mastering_id)) break;
    if (j==array_length(dsd_rates)) append_choice(choices,sizeof(choices),id);
  }
  lsx_fail("--encode: choose %s",choices);
}

/* Getopts has no stateful start, no allocations, and only records intent. */
int lsx_dsd_profile_parse(char const *text, int encode, int *out, uint32_t *native)
{
  size_t i;
  if (!text || !out || !native) return 0;
  *native=0;
  if (encode) {
    for (i=0;i<sizeof(encode_names)/sizeof(*encode_names);++i) {
      if (encode_names[i].id && !strcmp(text,encode_names[i].id)) {
        *out=encode_names[i].kind;*native=encode_names[i].hz;return 1;
      }
      if (!strcmp(text,encode_names[i].name)) {*out=encode_names[i].kind;return 1;}
    }
  }
  for (i=0;i<sizeof(dsd_rates)/sizeof(dsd_rates[0]);i++) {
    char const *master=encode?dsd_rates[i].encode_mastering_id:dsd_rates[i].decode_mastering_id;
    char const *w=dsd_rates[i].decode_wideband_id;
    if (master && !strcmp(text,master)) {*out=0;*native=dsd_rates[i].hz;return 1;}
    if (!encode && w && !strcmp(text,w)) {*out=1;*native=dsd_rates[i].hz;return 1;}
  }

  /* Decoder aliases are unified: mastering is the former v1 bank.
   * Exact unversioned IDs pin their native clocks; retired spellings fail. */
  if (!strcmp(text,"mastering")) {
    *out=encode?LSX_DSD_ENCODE_MASTERING:LSX_DSD_PROFILE_MASTERING;
    return 1;
  }
  if (!encode && !strcmp(text,"wideband")) { *out=1; return 1; }
  return 0;
}
static int parse_rate(char const *text, uint32_t *rate)
{
  char *end;
  double v;
  errno=0;
  if (lsx_dsd_rate_name_parse(text,rate)) return 1;
  v=strtod(text,&end);
  return end != text && !*end && !errno && lsx_dsd_integer_rate(v,rate);
}
static int dsd_getopts(sox_effect_t *eff, int argc, char **argv)
{
  lsx_dsd_effect_options *opt=eff->priv;
  int i, is_encode=!strcmp(eff->handler.name,"pcmdsd"), profile;
  int seen_profile=0, seen_level=0, seen_reference=0, seen_rate=0;
  memset(opt,0,sizeof(*opt));
  opt->profile=LSX_DSD_PROFILE_MASTERING;
  opt->encode=LSX_DSD_ENCODE_MASTERING;
  opt->sdm12_workers=LSX_SDM12_DEFAULT_WORKERS;
  opt->sdm7_workers=LSX_SDM7_DEFAULT_WORKERS;
  opt->level=LSX_DSD_LEVEL_PRESERVE;
  opt->reference=LSX_DSD_REF_AUTO;
  opt->clip=LSX_DSD_CLIP_WARN;
  opt->bandwidth=LSX_DSD_BANDWIDTH_ADAPT;
  for (i=1;i<argc;++i) {
    if (!strcmp(argv[i],"-p") && i+1<argc) {
      if (seen_profile++ || !lsx_dsd_profile_parse(argv[++i],is_encode,&profile,&opt->pinned_native_hz)) goto invalid;
      if (is_encode) opt->encode=(lsx_dsd_encode)profile;
      else opt->profile=(lsx_dsd_decode)profile;
      opt->profile_specified=1;
    } else if (!is_encode && !strcmp(argv[i],"-l") && i+1<argc) {
      if (seen_level++ || (strcmp(argv[++i],"preserve") && strcmp(argv[i],"sacd"))) goto invalid;
      opt->level=!strcmp(argv[i],"sacd")?LSX_DSD_LEVEL_SACD:LSX_DSD_LEVEL_PRESERVE;
      opt->level_specified=1;
    } else if (is_encode && !strcmp(argv[i],"--reference") && i+1<argc) {
      char const *s=argv[++i];
      if (seen_reference++) goto invalid;
      if (!strcmp(s,"auto")) opt->reference=LSX_DSD_REF_AUTO;
      else if (!strcmp(s,"pcm")) opt->reference=LSX_DSD_REF_PCM;
      else if (!strcmp(s,"dsd")) opt->reference=LSX_DSD_REF_DSD;
      else goto invalid;
      opt->reference_specified=1;
    } else if (argv[i][0]!='-' && !seen_rate++) {
      if (!parse_rate(argv[i],&opt->rate_hz)) goto invalid;
    } else goto invalid;
  }
  if (is_encode && !seen_rate) goto invalid;
  if (opt->rate_hz) eff->out_signal.rate=opt->rate_hz;
  if (is_encode) eff->out_signal.precision=1;
  else eff->out_signal.precision=SOX_SAMPLE_PRECISION;
  return SOX_SUCCESS;
invalid:
  lsx_fail("invalid %s options; see --help-effect %s",eff->handler.name,eff->handler.name);
  return SOX_EOF;
}

lsx_dsd_effect_options lsx_dsd_effect_get_options(sox_effect_t const *effect)
{
  lsx_dsd_effect_options defaults={0};
  defaults.profile=LSX_DSD_PROFILE_MASTERING;
  defaults.level=LSX_DSD_LEVEL_PRESERVE;
  defaults.reference=LSX_DSD_REF_AUTO;
  if (effect && (!strcmp(effect->handler.name,"dsdpcm") ||
                 !strcmp(effect->handler.name,"pcmdsd")))
    return *(lsx_dsd_effect_options const *)effect->priv;
  return defaults;
}

/* CLI policy is injected after option parsing, before effects are cloned. */
void lsx_dsd_effect_apply_policy(sox_effect_t *effect, const lsx_dsd_policy *policy)
{
  lsx_dsd_effect_options *opt;
  if (!effect || !policy) return;
  if (!strcmp(effect->handler.name,"pcmdsd")) {
    opt=effect->priv;
    if (!opt->profile_specified) {
      opt->encode=policy->encode;
      opt->pinned_native_hz=policy->encode_pinned_native_hz;
    }
    opt->sdm12_workers=policy->sdm12_workers;
    opt->sdm7_workers=policy->sdm7_workers;
    opt->clip=policy->clip;
    opt->headroom=policy->headroom;
    opt->headroom_db=policy->headroom_db;
    return;
  }
  if (strcmp(effect->handler.name,"dsdpcm")) return;
  opt=effect->priv;
  /* The planner already resolves global selectors versus effect-local options.
   * Apply the same inherited choices to the executing effect, but leave the
   * *_specified flags untouched so conflict and precedence checks still
   * recognize only options supplied directly to dsdpcm. */
  if (!opt->profile_specified) {
    opt->profile=policy->decode;
    opt->pinned_native_hz=policy->decode_pinned_native_hz;
  }
  if (!opt->level_specified) opt->level=policy->level;
  opt->clip=policy->clip;
  opt->bandwidth=policy->bandwidth;
}

const sox_effect_handler_t *lsx_dsdpcm_effect_fn(void)
{
  static sox_effect_handler_t h={"dsdpcm", "[-p mastering|wideband|decode.<profile>.dsdNNN] [-l preserve|sacd] [rate]",
    SOX_EFF_RATE | SOX_EFF_PREC, dsd_getopts, lsx_dsdpcm_start,
    lsx_dsdpcm_flow, lsx_dsdpcm_drain, lsx_dsdpcm_stop, NULL, sizeof(lsx_dsdpcm_private), NULL, NULL, NULL};
  return &h;
}
const sox_effect_handler_t *lsx_pcmdsd_effect_fn(void)
{
  static sox_effect_handler_t h={"pcmdsd", "[-p " LSX_DSD_ENCODE_HELP "] [--reference auto|pcm|dsd] rate",
    SOX_EFF_RATE | SOX_EFF_PREC, dsd_getopts, lsx_pcmdsd_start,
    lsx_pcmdsd_flow, lsx_pcmdsd_drain, lsx_pcmdsd_stop, NULL, sizeof(lsx_pcmdsd_private), NULL, NULL, NULL};
  return &h;
}
