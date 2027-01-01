#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
/* Phase 05A: bounded, private, unchanged-rate/channel binary64 coordinator.
 * The format adapters own container parsing and I/O. This stream has no
 * knowledge of argv, signal handlers, headers, or the legacy int32 carrier. */
#ifdef HAVE_CONFIG_H
#include "soxconfig.h"
#endif
#include "dsd_f64.h"
#include "pcmdsd.h"
#include "dsd_decode.h"
#include "sox_i.h" /* owned temporary file lifecycle */
#include "dsd_team.h"
#include "dsd_f64_batch.h"
#include "dsd_fir_batch.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>

static pcm_f64_progress failure(lsx_dsd_f64_stream *s, pcm_f64_status code)
{
  pcm_f64_progress p = {0,0,code};
  if (s) p.status=pcm_f64_latch(&s->failure,code);
  return p;
}

pcm_f64_status lsx_dsd_f64_init(lsx_dsd_f64_stream *s,
    const pcm_f64_format *f, const double *gains, size_t n,
    const unsigned *map)
{
  unsigned i;
  size_t k;
  pcm_f64_status rc;
  if (!s || !f || (n && !gains) || n>SIZE_MAX/sizeof(double))
    return PCM_F64_ARGUMENT;
  memset(s,0,sizeof(*s));
  s->failure.failed=PCM_F64_OK;
  rc=pcm_f64_format_init(&s->format,f->rate_hz,f->channels,
      f->length_known,f->total_frames);
  if (rc!=PCM_F64_OK) return rc;
  for (i=0;i<f->channels;i++) {
    unsigned from=map?map[i]:i;
    unsigned j;
    if (from>=f->channels) return PCM_F64_ARGUMENT;
    for (j=0;j<i;j++) if (s->role_map[j]==from) return PCM_F64_ARGUMENT;
    s->role_map[i]=from;
    if (from!=i) s->transformed=s->permuted=true;
  }
  /* Every source gain stays in order; no factor multiplication/fusion. */
  if (n) {
    s->gains=lsx_dsd_malloc(n*sizeof(double));
    if (!s->gains) return PCM_F64_IO;
    s->gain_count=n;
    for (k=0;k<n;k++) {
      pcm_f64_word_class kind;
      if (pcm_f64_classify(&gains[k],&kind)!=PCM_F64_OK ||
          kind!=PCM_F64_WORD_FINITE) {
        lsx_dsd_f64_destroy(s);
        return PCM_F64_NUMERIC;
      }
      s->gains[k]=gains[k];
      if (gains[k]!=1.) s->transformed=true;
    }
  }
  /* A pure finite word copy is legal even under hostile arithmetic controls.
   * Actual gain arithmetic validates the environment again per block. */
  if (s->transformed && n && pcm_f64_check_dsp_env()!=PCM_F64_OK) {
    for (k=0;k<n;k++) if (gains[k]!=1.) {
      lsx_dsd_f64_destroy(s);
      return PCM_F64_NUMERIC;
    }
  }
  return PCM_F64_OK;
}

pcm_f64_progress lsx_dsd_f64_process(lsx_dsd_f64_stream *s,
    pcm_f64_input in, pcm_f64_output out)
{
  pcm_f64_progress p={0,0,PCM_F64_ARGUMENT};
  pcm_f64_status rc;
  size_t frames, words, bytes, k, frame, channel;
  uint64_t next;
  if (!s) return p;
  if (pcm_f64_is_failure(s->failure.failed))
    return failure(s,s->failure.failed);
  if (s->finished) return failure(s,PCM_F64_STATE);
  rc=pcm_f64_validate_input(&s->format,in);
  if (rc!=PCM_F64_OK) return failure(s,rc);
  rc=pcm_f64_validate_output(&s->format,out);
  if (rc!=PCM_F64_OK) return failure(s,rc);
  if (!in.frames) {p.status=PCM_F64_NEED_INPUT;return p;}
  if (!out.capacity_frames) {p.status=PCM_F64_NEED_OUTPUT;return p;}
  frames=in.frames<out.capacity_frames?in.frames:out.capacity_frames;
  rc=pcm_f64_advance(&s->format,s->input_frames,frames,&next);
  if (rc!=PCM_F64_OK) return failure(s,rc);
  rc=pcm_f64_frame_storage(frames,s->format.channels,&words,&bytes);
  if (rc!=PCM_F64_OK) return failure(s,rc);
  /* Prevalidate the *whole* block: a bad word in a later channel must not
   * commit an earlier channel to a writer. The source remains immutable. */
  rc=pcm_f64_copy_finite(out.data,in.data,words,NULL);
  if (rc!=PCM_F64_OK) return failure(s,rc);
  for (k=0;k<s->gain_count;k++) {
    if (s->gains[k]==1.) continue; /* Preserve -0 and subnormal words. */
    if (pcm_f64_check_dsp_env()!=PCM_F64_OK)
      return failure(s,PCM_F64_NUMERIC);
    rc=pcm_f64_fixed_gain(out.data,out.data,words,s->gains[k],NULL);
    if (rc!=PCM_F64_OK) return failure(s,rc);
  }
  /* Fixed-size stack scratch: no per-frame/per-sample heap operations. */
  if (s->permuted) for (frame=0;frame<frames;frame++) {
    double slots[64];
    for (channel=0;channel<s->format.channels;channel++)
      memcpy(&slots[channel],out.data+frame*s->format.channels+
          s->role_map[channel],sizeof(double));
    memcpy(out.data+frame*s->format.channels,slots,
        s->format.channels*sizeof(double));
  }
  s->input_frames=next;
  if (UINT64_MAX-s->output_frames<(uint64_t)frames)
    return failure(s,PCM_F64_LIMIT);
  s->output_frames+=(uint64_t)frames;
  p.consumed_frames=p.produced_frames=frames;
  p.status=frames<in.frames?PCM_F64_NEED_OUTPUT:PCM_F64_OK;
  return p;
}

pcm_f64_progress lsx_dsd_f64_finish(lsx_dsd_f64_stream *s,
    pcm_f64_output out)
{
  pcm_f64_progress p={0,0,PCM_F64_ARGUMENT};
  pcm_f64_status rc;
  if (!s) return p;
  if (pcm_f64_is_failure(s->failure.failed))
    return failure(s,s->failure.failed);
  if (s->finished) {p.status=PCM_F64_DONE;return p;}
  rc=pcm_f64_validate_output(&s->format,out);
  if (rc!=PCM_F64_OK) return failure(s,rc);
  /* Latch EOF even when capacity=0. This PCM-only shape has no tail. */
  s->finished=true;
  if (s->format.length_known &&
      (s->input_frames!=s->format.total_frames ||
       s->output_frames!=s->input_frames))
    return failure(s,PCM_F64_IO);
  p.status=PCM_F64_DONE;
  return p;
}

void lsx_dsd_f64_destroy(lsx_dsd_f64_stream *s)
{
  if (!s) return;
  lsx_dsd_free(s->gains);
  memset(s,0,sizeof(*s));
}

/* One checked source-rate PCM spool. Not a general-purpose transaction.
 * fseek is only used to rewind to offset zero, but limit total storage to
 * signed file offsets for portability. All raw words are finite-admitted. */
static pcm_f64_status spool_latch(lsx_dsd_f64_spool *s,pcm_f64_status code)
{
  if (s->error==PCM_F64_OK) s->error=code;
  return s->error;
}
static pcm_f64_status spool_open(lsx_dsd_f64_spool *s,
    uint32_t source_hz,unsigned channels,unsigned limit)
{
  if (!s || !source_hz || !channels || channels>limit || sizeof(double)!=8)
    return PCM_F64_ARGUMENT;
  memset(s,0,sizeof(*s));
  s->source_hz=source_hz;s->channels=channels;
  s->file=lsx_tmpfile();
  if (!s->file)return spool_latch(s,PCM_F64_IO);
  return PCM_F64_OK;
}
pcm_f64_status lsx_dsd_f64_spool_open(lsx_dsd_f64_spool *s,uint32_t hz,unsigned channels)
{return spool_open(s,hz,channels,64);}
pcm_f64_status lsx_dsd_f64_spool_open_pair(lsx_dsd_f64_spool *s,uint32_t hz,unsigned channels)
{
  if (!channels || channels>64) return PCM_F64_ARGUMENT;
  return spool_open(s,hz,2*channels,128);
}
pcm_f64_status lsx_dsd_f64_spool_append(lsx_dsd_f64_spool *s,
    const double *words,size_t frames)
{
  size_t count,i;
  if (!s || !s->file)return PCM_F64_ARGUMENT;
  if (s->error!=PCM_F64_OK)return s->error;
  if (s->sealed || (frames && !words))return spool_latch(s,PCM_F64_STATE);
  if (frames>SIZE_MAX/s->channels ||
      (uint64_t)frames>UINT64_MAX-s->frames ||
      (uint64_t)frames>(uint64_t)INT64_MAX/(s->channels*sizeof(double))-s->frames)
    return spool_latch(s,PCM_F64_LIMIT);
  count=frames*s->channels;
  for (i=0;i<count;i++) {
    pcm_f64_word_class cls;
    if (pcm_f64_classify(words+i,&cls)!=PCM_F64_OK ||
        cls!=PCM_F64_WORD_FINITE)return spool_latch(s,PCM_F64_NUMERIC);
  }
  if (lsx_dsd_spool_reserve(s->file,(uint64_t)count*sizeof(double),&s->memory_file_bytes))
    return spool_latch(s,PCM_F64_IO);
  if (count && fwrite(words,sizeof(double),count,s->file)!=count)
    return spool_latch(s,PCM_F64_IO);
  s->frames+=(uint64_t)frames;
  return PCM_F64_OK;
}
pcm_f64_status lsx_dsd_f64_spool_rewind(lsx_dsd_f64_spool *s)
{
  if (!s || !s->file)return PCM_F64_ARGUMENT;
  if (s->error!=PCM_F64_OK)return s->error;
  if (s->sealed)return spool_latch(s,PCM_F64_STATE);
  if (fflush(s->file) || fseek(s->file,0,SEEK_SET))
    return spool_latch(s,PCM_F64_IO);
  s->read_frames=0;s->sealed=true;
  return PCM_F64_OK;
}
pcm_f64_progress lsx_dsd_f64_spool_read(lsx_dsd_f64_spool *s,
    double *output,size_t capacity)
{
  pcm_f64_progress p={0,0,PCM_F64_ARGUMENT};
  size_t count,take;
  if (!s || !s->file)return p;
  if (s->error!=PCM_F64_OK) {p.status=s->error;return p;}
  if (!s->sealed || (capacity && !output)) {
    p.status=spool_latch(s,PCM_F64_STATE);return p;
  }
  if (capacity>SIZE_MAX/s->channels) {
    p.status=spool_latch(s,PCM_F64_LIMIT);return p;
  }
  take=(uint64_t)capacity>s->frames-s->read_frames?
    (size_t)(s->frames-s->read_frames):capacity;
  count=take*s->channels;
  if ((count && fread(output,sizeof(double),count,s->file)!=count) ||
      ferror(s->file)) {
    p.status=spool_latch(s,PCM_F64_IO);return p;
  }
  /* The recorded count is not proof of physical EOF. Check before
   * admitting the final block, including an empty spool. */
  if (take==s->frames-s->read_frames &&
      (fgetc(s->file)!=EOF || ferror(s->file) || !feof(s->file))) {
    p.status=spool_latch(s,PCM_F64_IO);return p;
  }
  s->read_frames+=take;
  p.produced_frames=take;
  p.status=s->read_frames==s->frames?PCM_F64_DONE:PCM_F64_OK;
  return p;
}
pcm_f64_status lsx_dsd_f64_spool_close(lsx_dsd_f64_spool *s)
{
  pcm_f64_status status;
  if (!s)return PCM_F64_ARGUMENT;
  status=s->error;
  if (s->file && lsx_dsd_spool_close(s->file,&s->memory_file_bytes)!=0 && status==PCM_F64_OK)
    status=PCM_F64_IO;
  memset(s,0,sizeof(*s));
  return status;
}

/* Source input and DSD outputs are frame-interleaved; the existing composite
 * is mono and owns its state. Keep its per-channel input and bit buffers
 * separate, then submit output only after every channel agrees on progress. */
static sox_dsd_status_t encode_init_selected(lsx_dsd_f64_encoder *e,
    uint32_t source_hz, uint32_t native_hz, unsigned channels,
    double reference_scale, double attenuation, bool warn_and_clip,
    const char *profile_id, unsigned workers,unsigned paired)
{
  size_t i;
  const lsx_pcmdsd_profile *profile=lsx_pcmdsd_profile_find_id(native_hz,profile_id);
  if (!e || !source_hz || !channels || channels>64 ||
      (reference_scale!=.5 && reference_scale!=1.) ||
      !isfinite(attenuation) || attenuation<=0. || attenuation>1. ||
      !lsx_pcmdsd_f64_profile_supported(profile) || workers>3)
    return SOX_DSD_BAD_ARGUMENT;
  memset(e,0,sizeof(*e));
  e->channels=channels;e->native_hz=native_hz;e->source_hz=source_hz;
  if (paired) e->edge_planar=lsx_dsd_malloc((size_t)channels*LSX_DSD_F64_ENCODE_INPUT*sizeof(lsx_rate_pair));
  else e->planar=lsx_dsd_malloc((size_t)channels*LSX_DSD_F64_ENCODE_INPUT*sizeof(double));
  e->bits=lsx_dsd_malloc((size_t)channels*LSX_DSD_F64_ENCODE_OUTPUT*sizeof(sox_sample_t));
  if ((!e->planar && !e->edge_planar) || !e->bits) goto failure;
  for (i=0;i<channels;i++) {
    sox_dsd_status_t rc=paired?lsx_pcmdsd_create_profile_pair(source_hz,profile,
        reference_scale,(unsigned)i,0,workers,1,i?e->channel[0]:NULL,&e->channel[i]):
        lsx_pcmdsd_create_profile_paced_sibling(source_hz,profile,
        reference_scale,(unsigned)i,0,workers,i?e->channel[0]:NULL,&e->channel[i]);
    if (rc!=SOX_DSD_OK) goto failure;
    lsx_pcmdsd_set_gain(e->channel[i],attenuation);
    lsx_pcmdsd_set_clip(e->channel[i],warn_and_clip);
  }
  return SOX_DSD_OK;
failure:
  lsx_dsd_f64_encode_destroy(e);
  return SOX_DSD_UNSUPPORTED;
}

sox_dsd_status_t lsx_dsd_f64_encode_init_selected(lsx_dsd_f64_encoder *e,
    uint32_t source_hz,uint32_t native_hz,unsigned channels,double scale,
    double attenuation,bool clip,const char *profile,unsigned workers)
{return encode_init_selected(e,source_hz,native_hz,channels,scale,attenuation,clip,profile,workers,0);}
sox_dsd_status_t lsx_dsd_f64_encode_init_selected_pair(lsx_dsd_f64_encoder *e,
    uint32_t source_hz,uint32_t native_hz,unsigned channels,double scale,
    double attenuation,bool clip,const char *profile,unsigned workers)
{return encode_init_selected(e,source_hz,native_hz,channels,scale,attenuation,clip,profile,workers,1);}
sox_dsd_status_t lsx_dsd_f64_encode_init(lsx_dsd_f64_encoder *e,
    uint32_t source_hz,uint32_t native_hz,unsigned channels,
    double reference_scale,double attenuation,bool warn_and_clip)
{
  const lsx_pcmdsd_profile *profile=lsx_pcmdsd_f64_profile_find(native_hz);
  return lsx_dsd_f64_encode_init_selected(e,source_hz,native_hz,channels,
      reference_scale,attenuation,warn_and_clip,profile?profile->id:NULL,0);
}

static sox_dsd_status_t encoder_failure(lsx_dsd_f64_encoder *e,
    sox_dsd_status_t status)
{
  if (!e->error) e->error=status;
  return e->error;
}

#define ENCODE_PACKED_STRIDE ((LSX_DSD_F64_ENCODE_OUTPUT+7u)/8u)

int lsx_dsd_f64_encode_packed_supported(const lsx_dsd_f64_encoder *e)
{
  unsigned c;
  if (!e || !e->channels || e->peak_only) return 0;
  for (c=0;c<e->channels;++c)
    if (!lsx_pcmdsd_packed_supported(e->channel[c])) return 0;
  return 1;
}

/* The same bounded scratch allocation is used as bytes or sign words, never
 * both in one call. Only a successful enclosing encoder result exposes it. */
static void publish_packed(const lsx_dsd_f64_encoder *e,
    sox_dsd_packed_block_t *b,size_t frames)
{
  if (!b || !frames) return;
  b->data=(const uint8_t *)e->bits;
  b->bytes=e->channels*ENCODE_PACKED_STRIDE;
  b->frames=frames;b->channels=e->channels;
  b->channel_stride=ENCODE_PACKED_STRIDE;b->byte_stride=1;
  b->bit_order=SOX_DSD_PACKED_MSB;b->last_valid_bits=(unsigned)((frames-1)%8+1);
}

/* The immutable source-block contract is shared by serial and batched
 * execution. Called only by the coordinator, before either lane advances. */
/* Only called after the block's IEEE storage check. Classify the
 * exponent as integer bits, with no FP operation on untrusted words. */
static int encoder_finite_word(const double *word)
{
  uint64_t bits;
  memcpy(&bits,word,sizeof(bits));
  return (bits & UINT64_C(0x7ff0000000000000))!=UINT64_C(0x7ff0000000000000);
}

/* The first word of a source block that is not finite. */
static size_t poison(lsx_dsd_f64_encoder *e,const double *input,size_t n)
{
  const unsigned w=e->edge_planar?2u:1u;
  size_t i;
  if (e->poisoned) return 0;
  for (i=0;i<n*e->channels*w;++i) if (!encoder_finite_word(&input[i])) {
    e->poisoned=true;e->poison=input[i];
    e->poison_channel=(unsigned)(i/w%e->channels);
    return i/w/e->channels; /* the frames before it */
  }
  return n;
}

static sox_dsd_status_t encoder_admit(lsx_dsd_f64_encoder *e,const double *input,
    size_t available,bool owned,uint64_t generation,size_t offset,size_t *at)
{
  size_t frame,c;bool retain=false;
  *at=0;
  if (owned) {
    if (e->owned_frames) {
      if (generation!=e->owned_generation || offset!=e->owned_at ||
          available!=e->owned_frames-e->owned_at ||
          generation>e->source_frames ||
          e->source_frames-generation!=offset)
        return encoder_failure(e,SOX_DSD_BAD_ARGUMENT);
      *at=e->owned_at;
      retain=true;
    } else if (offset || generation!=e->source_frames)
      return encoder_failure(e,SOX_DSD_BAD_ARGUMENT);
  } else {
    /* Borrowed memory may change even at the same address. */
    e->owned_frames=e->owned_at=0;
  }
  /* Whole-block finite admission precedes any per-channel state changes.
   * This is a metadata/word test, not a source amplitude limiter. A suffix
   * of a successfully admitted immutable generation has the same proof. */
  if (!retain) {
    if (available && pcm_f64_check_ieee_storage()!=PCM_F64_OK)
      return encoder_failure(e,SOX_DSD_NUMERIC_ERROR);
    for (frame=0;frame<available;frame++) for (c=0;c<e->channels;c++) {
      const double *word=input+(frame*e->channels+c)*(e->edge_planar?2:1);
      if (!encoder_finite_word(word) || (e->edge_planar && !encoder_finite_word(word+1))) {
        poison(e,input,available);
        return SOX_DSD_OK;
      }
      if (e->edge_planar) {
        e->edge_planar[c*LSX_DSD_F64_ENCODE_INPUT+frame]=(lsx_rate_pair){word[0],word[1]};
      } else e->planar[c*LSX_DSD_F64_ENCODE_INPUT+frame]=*word;
    }
    if (owned) {
      e->owned_generation=generation;
      e->owned_frames=available;
      e->owned_at=0;
    }
  }
  return SOX_DSD_OK;
}

/* Threaded encoder. The coordinator copies admitted source frames into a
 * planar batch and publishes finished decisions; the team runs two tasks per
 * channel, one batch apart: the front end (SRC, FIR, interpolation, gain and
 * clip) of the newest batch, and the modulator of the batch before it. The
 * DSD1024 stereo controller modulates two channels in one task. Every task
 * is the serial code on the serial stream, cut at other positions, so the
 * thread count cannot reach a decision. Two buffers per connection let the
 * coordinator fill and drain while a round runs. */
#define TEAM_DECISIONS 65536u         /* target decisions per channel and round */
#define SERIAL_DECISIONS 4096u        /* the same without a team: in the caller */
#define TEAM_ROOM(n) ((size_t)3*(n)/2) /* room for one late SRC block */
enum { TEAM_BACK, TEAM_FRONT, TEAM_SCAN };
typedef struct {
  size_t used,made,out;
  double top[2];                      /* largest magnitude in each mid buffer */
  uint64_t before[2];                 /* clipped words before each of them */
  sox_dsd_status_t front,back;
  char apart[64];                     /* lanes finish in different threads */
} encode_lane;
struct lsx_dsd_f64_encode_team {
  lsx_dsd_team *team;                 /* NULL: the caller runs the tasks */
  lsx_dsd_team_job job;
  size_t batch,width,stride;          /* frames, doubles per word, bytes */
  size_t room;                        /* words per channel of a mid buffer */
  size_t cut;                         /* words that the modulators may take */
  uint64_t modulated;                 /* native words so far */
  int flush,dry,broken;               /* as in dsd_f64_batch.c */
  sox_dsd_status_t stop;              /* follows the waiting decisions */
  double *in[2],*mid[2];              /* planar per channel */
  uint8_t *out[2];                    /* planar MSB-first decisions */
  size_t in_n[2],in_at,mid_n[2],out_n,out_at;
  unsigned stage,mid_w,out_w;         /* buffer being filled */
  int running,ran_front,ran_back,eof,final,front_done,back_done,scan;
  struct {unsigned char kind,channel;} task[128];
  encode_lane lane[64];
};

static void encode_task(void *opaque,unsigned index)
{
  lsx_dsd_f64_encoder *e=opaque;
  struct lsx_dsd_f64_encode_team *t=e->team;
  const unsigned c=t->task[index].channel;
  encode_lane *l=&t->lane[c];
  lsx_pcmdsd *p=e->channel[c];
  if (t->task[index].kind==TEAM_BACK) {
    const double *in=t->mid[!t->mid_w]+c*t->room;
    const size_t n=t->cut;
    const int last=t->front_done && n==t->mid_n[!t->mid_w] && !t->broken;
    uint8_t *out=t->out[t->out_w]+c*t->stride;
    lsx_pcmdsd_back_known(p,l->top[!t->mid_w]);
    if (c+1<e->channels && lsx_pcmdsd_sdm1024_pair_supported(p,e->channel[c+1])) {
      size_t made[2];
      sox_dsd_status_t status[2];
      lsx_pcmdsd_back_known(e->channel[c+1],l[1].top[!t->mid_w]);
      lsx_pcmdsd_back_pair(p,e->channel[c+1],in,in+t->room,n,last,out,t->stride,made,status);
      l->back=status[0];l[1].back=status[1];l->out=made[0];l[1].out=made[1];
    } else {
      if (!t->team && e->channels>1) lsx_pcmdsd_serial_handoff(p,e->channel[c?c-1:e->channels-1]);
      memset(out,0,t->stride);
      l->back=lsx_pcmdsd_back(p,in,n,last,out,&l->out);
    }
  } else {
    const double *in=t->in[!t->stage]+(c*t->batch+t->in_at)*t->width;
    const size_t offered=t->in_n[!t->stage]-t->in_at;
    const int scan=t->task[index].kind==TEAM_SCAN;
    double *out=scan?NULL:t->mid[t->mid_w]+c*t->room;
    size_t used=0,made=0;
    sox_dsd_status_t rc=SOX_DSD_NEED_INPUT;
    sox_sample_t discard[LSX_DSD_F64_ENCODE_OUTPUT];
    l->before[t->mid_w]=lsx_pcmdsd_clipped(p);
    for (;;) {
      const int finish=used==offered && t->final;
      size_t ni=offered-used,no=scan?LSX_DSD_F64_ENCODE_OUTPUT:t->room-made;
      if (used==offered && !finish && !t->flush) break;
      if (!no) {rc=SOX_DSD_NEED_OUTPUT;break;}
      if (!scan) rc=lsx_pcmdsd_front(p,finish?NULL:in+used*t->width,&ni,out+made,&no,finish);
      else if (finish) {ni=0;rc=lsx_pcmdsd_finish(p,discard,&no);}
      else if (t->width==2) rc=lsx_pcmdsd_process_pair(p,(const lsx_rate_pair *)(const void *)(in+2*used),&ni,discard,&no);
      else rc=lsx_pcmdsd_process(p,in+used,&ni,discard,&no);
      if (rc!=SOX_DSD_NEED_INPUT && rc!=SOX_DSD_NEED_OUTPUT && rc!=SOX_DSD_DONE) break;
      used+=ni;made+=no;
      if (rc==SOX_DSD_DONE) break;
      if (!ni && !no) {
        if (t->flush && used==offered) rc=SOX_DSD_NEED_INPUT;
        else rc=SOX_DSD_NUMERIC_ERROR;
        break;
      }
    }
    if (!scan) l->top[t->mid_w]=lsx_dsd_abs_max(out,made,0.);
    l->used=used;l->made=made;l->front=rc;
  }
}

static void team_run(lsx_dsd_f64_encoder *e)
{
  struct lsx_dsd_f64_encode_team *t=e->team;
  unsigned i;
  if (t->team) lsx_dsd_team_submit(t->team,&t->job);
  else for (i=0;i<t->job.tasks;++i) encode_task(e,i);
}
static void team_finished(lsx_dsd_f64_encoder *e)
{
  if (e->team->team) lsx_dsd_team_wait(e->team->team,&e->team->job);
  e->team->running=0;
}

/* Source frames before native word at. */
static uint64_t source_position(const lsx_dsd_f64_encoder *e,uint64_t at)
{
  return at/e->native_hz*e->source_hz+at%e->native_hz*e->source_hz/e->native_hz;
}

/* The stream fails at native word t->modulated, word cut of the modulators'
 * buffer. The report of every channel holds what comes before it. */
static void team_failed(lsx_dsd_f64_encoder *e,sox_dsd_status_t why)
{
  struct lsx_dsd_f64_encode_team *t=e->team;
  const unsigned from=!t->mid_w;
  unsigned c;
  t->stop=why;
  for (c=0;c<e->channels;++c) lsx_pcmdsd_rewind(e->channel[c],source_position(e,t->modulated),
      t->lane[c].before[from]+lsx_pcmdsd_clips(e->channel[c],t->mid[from]+c*t->room,t->cut));
}

/* Wait for the running round and take its results. A failure in an earlier
 * stage of the stream (the modulator) is reported before a later one. */
static sox_dsd_status_t team_settle(lsx_dsd_f64_encoder *e)
{
  struct lsx_dsd_f64_encode_team *t=e->team;
  const encode_lane *l=t->lane;
  unsigned c;
  if (!t->running) return e->error;
  team_finished(e);
  if (t->ran_back) {
    const size_t n=t->mid_n[!t->mid_w];
    for (c=0;c<e->channels;++c) if (l[c].back!=SOX_DSD_OK) {
      team_failed(e,l[c].back);
      return encoder_failure(e,l[c].back);
    }
    for (c=1;c<e->channels;++c) if (l[c].out!=l->out) return encoder_failure(e,SOX_DSD_NUMERIC_ERROR);
    t->out_n=l->out;t->out_at=0;t->out_w^=1u;
    t->modulated+=t->cut;
    if (t->cut<n) {
      for (c=0;c<e->channels;++c) {
        const double *x=t->mid[!t->mid_w]+c*t->room+t->cut;
        if (!lsx_pcmdsd_admissible(e->channel[c],x,1)) {lsx_pcmdsd_refuse(e->channel[c],*x);break;}
      }
      team_failed(e,SOX_DSD_NUMERIC_ERROR);
      return SOX_DSD_OK;
    }
    if (t->broken && t->front_done) {
      for (c=0;c<e->channels;++c) if (lsx_pcmdsd_front_settle(e->channel[c])!=SOX_DSD_OK) break;
      team_failed(e,SOX_DSD_NUMERIC_ERROR);
      return SOX_DSD_OK;
    }
    t->mid_n[!t->mid_w]=0;
    if (t->front_done) t->back_done=1;
  }
  if (t->ran_front && !t->scan) {
    size_t used=l->used,made=l->made;
    int ends=0;
    for (c=0;c<e->channels;++c) t->broken|=lsx_pcmdsd_front_ends(e->channel[c]);
    if (t->broken) {
      /* The channels that go on take the same input; the words that all have
       * are the last. */
      for (c=0;c<e->channels;++c) {
        used=max(used,l[c].used);
        if (l[c].made<made) made=l[c].made;
        ends|=lsx_pcmdsd_front_ends(e->channel[c]) && l[c].made<t->room;
      }
      t->in_at+=used;t->front_done=ends;
      t->mid_n[t->mid_w]=made;t->mid_w^=1u;
      return SOX_DSD_OK;
    }
  }
  if (t->ran_front) {
    for (c=0;c<e->channels;++c)
      if (l[c].front!=SOX_DSD_NEED_INPUT && l[c].front!=SOX_DSD_NEED_OUTPUT &&
          l[c].front!=SOX_DSD_DONE) {
        sox_dsd_status_t why=t->scan?l[c].front:lsx_pcmdsd_front_settle(e->channel[c]);
        return encoder_failure(e,why!=SOX_DSD_OK?why:SOX_DSD_NUMERIC_ERROR);
      }
    for (c=1;c<e->channels;++c)
      if (l[c].used!=l->used || l[c].made!=l->made ||
          (l[c].front==SOX_DSD_DONE)!=(l->front==SOX_DSD_DONE))
        return encoder_failure(e,SOX_DSD_NUMERIC_ERROR);
    t->in_at+=l->used;
    t->front_done=l->front==SOX_DSD_DONE;
    t->dry=!l->made;
    if (t->scan) {
      t->out_n=l->made;t->out_at=0;t->back_done=t->front_done;
    } else {
      t->mid_n[t->mid_w]=l->made;t->mid_w^=1u;
    }
  }
  return SOX_DSD_OK;
}

/* Finish the running round and start the next. The caller has drained the
 * previous decisions. */
static sox_dsd_status_t team_advance(lsx_dsd_f64_encoder *e)
{
  struct lsx_dsd_f64_encode_team *t=e->team;
  unsigned c,active,n=0;
  sox_dsd_status_t rc=t->stop?encoder_failure(e,t->stop):team_settle(e);
  if (rc!=SOX_DSD_OK || t->stop) return rc;
  if (t->in_at==t->in_n[!t->stage] && (t->in_n[t->stage]==t->batch || t->eof || t->flush)) {
    t->in_n[!t->stage]=t->in_at=0;
    t->stage^=1u;
  }
  active=!t->stage;
  t->final=t->eof && !t->in_n[t->stage];
  t->ran_front=!t->front_done && (t->in_at<t->in_n[active] || t->final || (t->flush && !t->dry));
  t->ran_back=!t->scan && !t->back_done && (t->mid_n[!t->mid_w] || t->front_done);
  if (t->ran_back) {
    t->cut=t->mid_n[!t->mid_w];
    for (c=0;c<e->channels;++c)
      if (!(t->lane[c].top[!t->mid_w]<=lsx_pcmdsd_input_limit(e->channel[c])))
        t->cut=lsx_pcmdsd_admissible(e->channel[c],t->mid[!t->mid_w]+c*t->room,t->cut);
  }
  if (t->ran_back) for (c=0;c<e->channels;++c) {
    t->task[n].kind=TEAM_BACK;t->task[n++].channel=(unsigned char)c;
    if (c+1<e->channels && lsx_pcmdsd_sdm1024_pair_supported(e->channel[c],e->channel[c+1])) ++c;
  }
  if (t->ran_front) for (c=0;c<e->channels;++c) {
    t->task[n].kind=t->scan?TEAM_SCAN:TEAM_FRONT;t->task[n++].channel=(unsigned char)c;
  }
  if (!n) return SOX_DSD_OK;
  t->job.tasks=n;t->running=1;
  team_run(e);
  return SOX_DSD_OK;
}

/* Publish up to capacity finished decisions. */
static size_t team_drain(lsx_dsd_f64_encoder *e,sox_sample_t *output,
    sox_dsd_packed_block_t *packed,size_t capacity)
{
  struct lsx_dsd_f64_encode_team *t=e->team;
  const size_t n=min(capacity,t->out_n-t->out_at);
  const uint8_t *bits=t->scan?NULL:t->out[!t->out_w];
  size_t i;unsigned c;
  if (!n) return 0;
  if (packed) {
    const unsigned offset=(unsigned)(t->out_at%8);
    packed->data=bits+t->out_at/8;
    packed->bytes=e->channels*t->stride-t->out_at/8;
    packed->frames=n;packed->channels=e->channels;
    packed->channel_stride=t->stride;packed->byte_stride=1;
    packed->bit_offset=offset;packed->bit_order=SOX_DSD_PACKED_MSB;
    packed->last_valid_bits=(unsigned)((offset+n-1)%8+1);
  } else if (!t->scan) for (c=0;c<e->channels;++c) {
    const uint8_t *b=bits+c*t->stride;
    for (i=0;i<n;++i) {
      const size_t at=t->out_at+i;
      output[i*e->channels+c]=(b[at/8]>>(7-at%8))&1u?SOX_SAMPLE_MAX:-SOX_SAMPLE_MAX;
    }
  }
  t->out_at+=n;
  if (t->out_at==t->out_n) t->out_at=t->out_n=0;
  return n;
}

/* Copy one offered block into the staging batch, all channels or none. */
static int team_stage(lsx_dsd_f64_encoder *e,const double *input,size_t n)
{
  const uint64_t exponent=UINT64_C(0x7ff0000000000000);
  struct lsx_dsd_f64_encode_team *t=e->team;
  const size_t w=t->width,step=e->channels*w;
  unsigned bad=0,c;
  size_t i,k;
  for (c=0;c<e->channels;++c) {
    double *to=t->in[t->stage]+(c*t->batch+t->in_n[t->stage])*w;
    const double *from=input+c*w;
    for (i=0;i<n;++i) for (k=0;k<w;++k) {
      uint64_t word;
      memcpy(&word,&from[i*step+k],sizeof(word));
      bad|=(word&exponent)==exponent;
      memcpy(&to[i*w+k],&word,sizeof(word));
    }
  }
  if (bad) return 0;
  t->dry=0;
  t->in_n[t->stage]+=n;
  return 1;
}

static sox_dsd_status_t batch_process(lsx_dsd_f64_encoder *e,const double *input,
    size_t *input_frames,size_t available,sox_sample_t *output,
    sox_dsd_packed_block_t *packed,size_t *output_frames,size_t capacity)
{
  lsx_dsd_f64_batch *b=e->batch;
  size_t used=0,made=0;
  if (available && pcm_f64_check_ieee_storage()!=PCM_F64_OK)
    return encoder_failure(e,SOX_DSD_NUMERIC_ERROR);
  do {
    if (!lsx_dsd_f64_batch_space(b) && !lsx_dsd_f64_batch_waiting(b)) {
      const sox_dsd_status_t rc=lsx_dsd_f64_batch_advance(b,0);
      if (rc!=SOX_DSD_OK) return encoder_failure(e,rc);
    }
    if (!made) made=lsx_dsd_f64_batch_drain(b,output,packed,capacity);
    used=min(available,lsx_dsd_f64_batch_space(b));
    if (used && !lsx_dsd_f64_batch_admit(b,input,used)) {
      used=poison(e,input,used);
      if (used) lsx_dsd_f64_batch_admit(b,input,used);
      break;
    }
  } while (available && !used && !made);
  if ((uint64_t)made>UINT64_MAX-e->encoded_frames) return encoder_failure(e,SOX_DSD_NUMERIC_ERROR);
  e->source_frames+=used;e->encoded_frames+=made;
  *input_frames=used;*output_frames=made;
  return used<available || lsx_dsd_f64_batch_waiting(b)?SOX_DSD_NEED_OUTPUT:SOX_DSD_NEED_INPUT;
}

/* EOF: produces at least one decision unless the stream is done. */
static sox_dsd_status_t batch_finish(lsx_dsd_f64_encoder *e,sox_sample_t *output,
    sox_dsd_packed_block_t *packed,size_t capacity,size_t *produced)
{
  lsx_dsd_f64_batch *b=e->batch;
  while (!lsx_dsd_f64_batch_waiting(b)) {
    sox_dsd_status_t rc;
    if (lsx_dsd_f64_batch_done(b)) return SOX_DSD_DONE;
    rc=lsx_dsd_f64_batch_advance(b,1);
    if (rc!=SOX_DSD_OK) return encoder_failure(e,rc);
  }
  *produced=lsx_dsd_f64_batch_drain(b,output,packed,capacity);
  return lsx_dsd_f64_batch_done(b)?SOX_DSD_DONE:SOX_DSD_NEED_OUTPUT;
}

static sox_dsd_status_t team_process(lsx_dsd_f64_encoder *e,const double *input,
    size_t *input_frames,size_t available,sox_sample_t *output,
    sox_dsd_packed_block_t *packed,size_t *output_frames,size_t capacity)
{
  struct lsx_dsd_f64_encode_team *t=e->team;
  size_t used=0,made=0;
  if (available && pcm_f64_check_ieee_storage()!=PCM_F64_OK)
    return encoder_failure(e,SOX_DSD_NUMERIC_ERROR);
  do {
    if ((t->in_n[t->stage]==t->batch || t->stop) && !t->out_n && team_advance(e)!=SOX_DSD_OK) return e->error;
    if (!made) made=team_drain(e,output,packed,capacity);
    used=t->stop?0:min(available,t->batch-t->in_n[t->stage]);
    if (used && !team_stage(e,input,used)) {
      used=poison(e,input,used);
      if (used) team_stage(e,input,used);
      break;
    }
  } while (available && !used && !made);
  if ((uint64_t)made>UINT64_MAX-e->encoded_frames) return encoder_failure(e,SOX_DSD_NUMERIC_ERROR);
  e->source_frames+=used;e->encoded_frames+=made;
  *input_frames=used;*output_frames=made;
  return used<available || t->out_n?SOX_DSD_NEED_OUTPUT:SOX_DSD_NEED_INPUT;
}

/* EOF: produces at least one decision unless the stream is done. */
static sox_dsd_status_t team_finish(lsx_dsd_f64_encoder *e,sox_sample_t *output,
    sox_dsd_packed_block_t *packed,size_t capacity,size_t *produced)
{
  struct lsx_dsd_f64_encode_team *t=e->team;
  t->eof=1;
  while (!t->out_n) {
    if (t->back_done && !t->running) return SOX_DSD_DONE;
    if (team_advance(e)!=SOX_DSD_OK) return e->error;
  }
  *produced=team_drain(e,output,packed,capacity);
  return !t->out_n && t->back_done && !t->running?SOX_DSD_DONE:SOX_DSD_NEED_OUTPUT;
}

static void encode_team_destroy(lsx_dsd_f64_encoder *e)
{
  struct lsx_dsd_f64_encode_team *t=e->team;
  unsigned i;
  if (!t) return;
  if (t->running) team_finished(e);
  for (i=0;i<2;++i) {lsx_dsd_free(t->in[i]);lsx_dsd_free(t->mid[i]);lsx_dsd_free(t->out[i]);}
  lsx_dsd_free(t);
  e->team=NULL;
}

/* Hand a pristine encoder to a worker team that outlives it. Returns 0 and
 * leaves the encoder serial if the team, a diagnostic observer or the memory
 * budget does not allow it; that is never an error. */
int lsx_dsd_f64_encode_threads(lsx_dsd_f64_encoder *e,lsx_dsd_team *team)
{
  struct lsx_dsd_f64_encode_team *t;
  size_t pending=0,in_bytes,mid_bytes,out_bytes;
  uint64_t batch;
  unsigned c,i,decisions;
  if (!e || e->team || e->batch || !e->channels || e->error ||
      e->source_frames || e->encoded_frames || e->finishing || e->done || e->owned_frames) return 0;
  if (lsx_dsd_team_size(team)<2) team=NULL;
  decisions=team?TEAM_DECISIONS:SERIAL_DECISIONS;
  if (!e->peak_only && !e->edge_planar) {
    e->batch=lsx_dsd_f64_batch_create(e->channel,e->channels,e->source_hz,e->native_hz,team);
    if (e->batch) return team!=NULL;
  }
  if (!team && e->peak_only) return 0; /* the same counts frame by frame */
  if (!e->peak_only) for (c=0;c<e->channels;++c) {
    const size_t n=lsx_pcmdsd_back_pending(e->channel[c]);
    if (!lsx_pcmdsd_split(e->channel[c],0)) return 0;
    if (n>pending) pending=n;
  }
  batch=((uint64_t)decisions*e->source_hz+e->native_hz-1)/e->native_hz;
  if (batch<1) batch=1;
  if (batch>decisions) batch=decisions;
  in_bytes=(size_t)batch*e->channels*(e->edge_planar?2u:1u)*sizeof(double);
  mid_bytes=e->peak_only?0:TEAM_ROOM(decisions)*e->channels*sizeof(double);
  out_bytes=e->peak_only?0:((TEAM_ROOM(decisions)+pending)/8+8)*e->channels;
  if (!lsx_dsd_memory_fits(2*(uint64_t)(in_bytes+mid_bytes+out_bytes)+sizeof(*t))) return 0;
  t=lsx_dsd_calloc(1,sizeof(*t));
  if (!t) return 0;
  e->team=t;
  t->team=team;t->job.task=encode_task;t->job.context=e;
  t->batch=(size_t)batch;t->width=e->edge_planar?2u:1u;t->scan=e->peak_only;
  t->stride=out_bytes/e->channels;t->room=TEAM_ROOM(decisions);
  for (i=0;i<2;++i) {
    t->in[i]=lsx_dsd_malloc(in_bytes);
    t->mid[i]=mid_bytes?lsx_dsd_malloc(mid_bytes):NULL;
    t->out[i]=out_bytes?lsx_dsd_malloc(out_bytes):NULL;
    if (!t->in[i] || (mid_bytes && (!t->mid[i] || !t->out[i]))) {encode_team_destroy(e);return 0;}
  }
  if (!e->peak_only) for (c=0;c<e->channels;++c) {
    lsx_pcmdsd_split(e->channel[c],1);
    if (team) lsx_pcmdsd_concurrent(e->channel[c],c,e->channels);
  }
  return team!=NULL;
}

/* Stop the team's use of the channels, for reports after an early exit. */
void lsx_dsd_f64_encode_quiesce(lsx_dsd_f64_encoder *e)
{
  if (e && e->batch) {
    if (lsx_dsd_f64_batch_quiesce(e->batch) && !e->error) e->error=SOX_DSD_IO_ERROR;
  }
  if (e && e->team && e->team->running) {
    team_finished(e);
    if (!e->error) e->error=SOX_DSD_IO_ERROR; /* the round's results are dropped */
  }
}

/* Decisions per call worth offering to a packed writer. */
size_t lsx_dsd_f64_encode_capacity(const lsx_dsd_f64_encoder *e,int packed)
{
  return !e || !packed?LSX_DSD_F64_ENCODE_OUTPUT:e->batch?lsx_dsd_f64_batch_capacity(e->batch):
      e->team?e->team->stride*8:LSX_DSD_F64_ENCODE_OUTPUT;
}

static sox_dsd_status_t encode_process(lsx_dsd_f64_encoder *,const double *,size_t *,
    bool,uint64_t,size_t,sox_sample_t *,sox_dsd_packed_block_t *,size_t *);

/* After a failure: the source frames before it. */
static void encoder_position(lsx_dsd_f64_encoder *e)
{
  if (!e->error) return;
  if (e->batch) e->source_frames=lsx_dsd_f64_batch_failed_at(e->batch);
  else if (e->team && e->team->stop) e->source_frames=source_position(e,e->team->modulated);
}

sox_dsd_status_t lsx_dsd_f64_encode_flush(lsx_dsd_f64_encoder *e,sox_sample_t *output,
    sox_dsd_packed_block_t *packed,size_t *output_frames)
{
  size_t capacity,made=0;
  if (packed) sox_dsd_packed_block_init(packed);
  if (!e || !output_frames) return SOX_DSD_BAD_ARGUMENT;
  capacity=*output_frames;*output_frames=0;
  if (e->error) return e->error;
  if (!capacity || (!output && !packed) || e->finishing) return SOX_DSD_BAD_ARGUMENT;
  e->owned_frames=e->owned_at=0;
  if (e->batch) {
    lsx_dsd_f64_batch *b=e->batch;
    while (!lsx_dsd_f64_batch_waiting(b) && lsx_dsd_f64_batch_flush(b))
      if (lsx_dsd_f64_batch_advance(b,0)!=SOX_DSD_OK) {
        encoder_failure(e,SOX_DSD_NUMERIC_ERROR);encoder_position(e);return e->error;
      }
    made=lsx_dsd_f64_batch_drain(b,output,packed,capacity);
  } else if (e->team) {
    struct lsx_dsd_f64_encode_team *t=e->team;
    if (!t->flush) {t->flush=1;t->dry=0;}
    while (!t->out_n && (t->running || t->stop || !t->dry || t->mid_n[0] || t->mid_n[1] ||
        t->in_n[!t->stage]!=t->in_at || t->in_n[t->stage]))
      if (team_advance(e)!=SOX_DSD_OK) {encoder_position(e);return e->error;}
    made=team_drain(e,output,packed,capacity);
  } else {
    const bool poisoned=e->poisoned;
    size_t none=0;
    sox_dsd_status_t rc;
    e->poisoned=false;*output_frames=capacity;
    rc=encode_process(e,NULL,&none,false,0,0,output,packed,output_frames);
    e->poisoned=poisoned;
    return rc;
  }
  e->encoded_frames+=made;
  *output_frames=made;
  return SOX_DSD_NEED_INPUT;
}

/* A source word is not finite: first what came before it. */
static sox_dsd_status_t poison_step(lsx_dsd_f64_encoder *e,sox_sample_t *output,
    sox_dsd_packed_block_t *packed,size_t *output_frames,size_t capacity)
{
  sox_dsd_status_t rc;
  *output_frames=capacity;
  rc=lsx_dsd_f64_encode_flush(e,output,packed,output_frames);
  if (rc!=SOX_DSD_NEED_INPUT && rc!=SOX_DSD_NEED_OUTPUT) return rc;
  if (*output_frames) return SOX_DSD_NEED_OUTPUT;
  lsx_pcmdsd_refuse(e->channel[e->poison_channel],e->poison);
  return encoder_failure(e,SOX_DSD_NUMERIC_ERROR);
}

static sox_dsd_status_t encode_process(lsx_dsd_f64_encoder *e,
    const double *input, size_t *input_frames, bool owned,
    uint64_t generation, size_t offset,
    sox_sample_t *output, sox_dsd_packed_block_t *packed,size_t *output_frames)
{
  size_t available, capacity, used=0, produced=0, frame, c, at=0;
  sox_dsd_status_t rc=SOX_DSD_NEED_INPUT;
  if (packed) sox_dsd_packed_block_init(packed);
  if (!e || !input_frames || !output_frames) return SOX_DSD_BAD_ARGUMENT;
  available=*input_frames;capacity=*output_frames;
  *input_frames=*output_frames=0;
  if (e->error) return e->error;
  if (e->finishing || e->done) return encoder_failure(e,SOX_DSD_BAD_ARGUMENT);
  if (!capacity) return SOX_DSD_NEED_OUTPUT;
  if ((!output && !packed) || (available && !input) ||
      (packed && !lsx_dsd_f64_encode_packed_supported(e)))
    return encoder_failure(e,SOX_DSD_BAD_ARGUMENT);
  if (pcm_f64_check_dsp_env()!=PCM_F64_OK)
    return encoder_failure(e,SOX_DSD_UNSUPPORTED);
  if (owned && (!available || available>LSX_DSD_F64_ENCODE_INPUT))
    return encoder_failure(e,SOX_DSD_BAD_ARGUMENT);
  if (e->poisoned) return poison_step(e,output,packed,output_frames,capacity);
  if (e->team || e->batch) {
    if ((uint64_t)available>UINT64_MAX-e->source_frames ||
        (owned && (generation>e->source_frames || e->source_frames-generation!=offset)))
      return encoder_failure(e,SOX_DSD_BAD_ARGUMENT);
    rc=(e->batch?batch_process:team_process)(e,input,input_frames,available,output,packed,output_frames,capacity);
    encoder_position(e);
    return e->poisoned && !e->error && !*output_frames?poison_step(e,output,packed,output_frames,capacity):rc;
  }
  if (available>LSX_DSD_F64_ENCODE_INPUT) available=LSX_DSD_F64_ENCODE_INPUT;
  if (capacity>LSX_DSD_F64_ENCODE_OUTPUT) capacity=LSX_DSD_F64_ENCODE_OUTPUT;
  if ((uint64_t)available>UINT64_MAX-e->source_frames)
    return encoder_failure(e,SOX_DSD_NUMERIC_ERROR);
  rc=encoder_admit(e,input,available,owned,generation,offset,&at);
  if (rc!=SOX_DSD_OK) return rc;
  if (e->poisoned) return poison_step(e,output,packed,output_frames,capacity);
  for (c=0;c<e->channels;c++) {
    size_t n=available, m=capacity;
    int pair=c+1<e->channels && lsx_pcmdsd_sdm1024_pair_supported(e->channel[c],e->channel[c+1]);
    sox_dsd_status_t status;
    const double *in=e->planar?e->planar+c*LSX_DSD_F64_ENCODE_INPUT+at:NULL;
    const lsx_rate_pair *edges=e->edge_planar?e->edge_planar+c*LSX_DSD_F64_ENCODE_INPUT+at:NULL;
    if (e->channels>1)
      lsx_pcmdsd_serial_handoff(e->channel[c],e->channel[c?c-1:e->channels-1]);
    if (packed) {
      uint8_t *out=(uint8_t *)e->bits+c*ENCODE_PACKED_STRIDE;
      status=pair?(edges?lsx_pcmdsd_sdm1024_pair_pump_packed_pair(e->channel[c],e->channel[c+1],
          edges,edges+LSX_DSD_F64_ENCODE_INPUT,&n,out,&m,0):
          lsx_pcmdsd_sdm1024_pair_pump_packed(e->channel[c],e->channel[c+1],
          in,in+LSX_DSD_F64_ENCODE_INPUT,&n,out,&m,0)):
          edges?lsx_pcmdsd_pump_packed_pair(e->channel[c],edges,&n,out,&m,0):
          lsx_pcmdsd_pump_packed(e->channel[c],in,&n,out,&m,0);
    } else {
      status=pair?(edges?lsx_pcmdsd_sdm1024_pair_pump_pair(e->channel[c],e->channel[c+1],
          edges,edges+LSX_DSD_F64_ENCODE_INPUT,&n,
          e->bits+c*LSX_DSD_F64_ENCODE_OUTPUT,e->bits+(c+1)*LSX_DSD_F64_ENCODE_OUTPUT,&m,0):
          lsx_pcmdsd_sdm1024_pair_pump(e->channel[c],e->channel[c+1],
          in,in+LSX_DSD_F64_ENCODE_INPUT,&n,
          e->bits+c*LSX_DSD_F64_ENCODE_OUTPUT,e->bits+(c+1)*LSX_DSD_F64_ENCODE_OUTPUT,&m,0)):
          edges?lsx_pcmdsd_process_pair(e->channel[c],edges,&n,e->bits+c*LSX_DSD_F64_ENCODE_OUTPUT,&m):
          lsx_pcmdsd_process(e->channel[c],in,&n,e->bits+c*LSX_DSD_F64_ENCODE_OUTPUT,&m);
    }
    if (status!=SOX_DSD_NEED_INPUT && status!=SOX_DSD_NEED_OUTPUT)
      return encoder_failure(e,status);
    if (c && (n!=used || m!=produced))
      return encoder_failure(e,SOX_DSD_NUMERIC_ERROR);
    used=n;produced=m;rc=status;
    if (pair) ++c;
  }
  if ((uint64_t)produced>UINT64_MAX-e->encoded_frames || (owned && used>available))
    return encoder_failure(e,SOX_DSD_NUMERIC_ERROR);
  if (!packed && !e->peak_only)
    for (frame=0;frame<produced;frame++) for (c=0;c<e->channels;c++)
      output[frame*e->channels+c]=e->bits[c*LSX_DSD_F64_ENCODE_OUTPUT+frame];
  e->source_frames+=used;e->encoded_frames+=produced;
  if (owned) {
    e->owned_at+=used;
    if (e->owned_at==e->owned_frames) e->owned_frames=e->owned_at=0;
  }
  *input_frames=used;*output_frames=produced;
  publish_packed(e,packed,produced);
  return rc;
}

sox_dsd_status_t lsx_dsd_f64_encode_process(lsx_dsd_f64_encoder *e,
    const double *input, size_t *input_frames,
    sox_sample_t *output, size_t *output_frames)
{
  return encode_process(e,input,input_frames,false,0,0,output,NULL,output_frames);
}

sox_dsd_status_t lsx_dsd_f64_encode_process_owned(lsx_dsd_f64_encoder *e,
    const double *input, size_t *input_frames,uint64_t generation,size_t offset,
    sox_sample_t *output, size_t *output_frames)
{
  return encode_process(e,input,input_frames,true,generation,offset,output,NULL,output_frames);
}

sox_dsd_status_t lsx_dsd_f64_encode_process_owned_packed(lsx_dsd_f64_encoder *e,
    const double *input,size_t *input_frames,uint64_t generation,size_t offset,
    sox_dsd_packed_block_t *packed,size_t *output_frames)
{
  if (!packed) return SOX_DSD_BAD_ARGUMENT;
  return encode_process(e,input,input_frames,true,generation,offset,NULL,packed,output_frames);
}

static sox_dsd_status_t encode_finish(lsx_dsd_f64_encoder *e,
    sox_sample_t *output,sox_dsd_packed_block_t *packed,size_t *output_frames)
{
  size_t capacity,produced=0,frame,c;
  sox_dsd_status_t rc=SOX_DSD_DONE;
  uint64_t expected;
  if (packed) sox_dsd_packed_block_init(packed);
  if (!e || !output_frames) return SOX_DSD_BAD_ARGUMENT;
  capacity=*output_frames;*output_frames=0;
  if (e->error) return e->error;
  if (e->done) return SOX_DSD_DONE;
  if (e->owned_frames) return encoder_failure(e,SOX_DSD_BAD_ARGUMENT);
  e->finishing=true; /* Latch EOF even when the caller has zero capacity. */
  if (!capacity) return SOX_DSD_NEED_OUTPUT;
  if ((!output && !packed) || (packed && !lsx_dsd_f64_encode_packed_supported(e)))
    return encoder_failure(e,SOX_DSD_BAD_ARGUMENT);
  if (pcm_f64_check_dsp_env()!=PCM_F64_OK)
    return encoder_failure(e,SOX_DSD_UNSUPPORTED);
  if (e->team || e->batch) {
    rc=(e->batch?batch_finish:team_finish)(e,output,packed,capacity,&produced);
    if (rc!=SOX_DSD_DONE && rc!=SOX_DSD_NEED_OUTPUT) {encoder_position(e);return rc;}
  }
  if (capacity>LSX_DSD_F64_ENCODE_OUTPUT) capacity=LSX_DSD_F64_ENCODE_OUTPUT;
  if (!e->team && !e->batch) for (c=0;c<e->channels;c++) {
    size_t n=capacity, ni=0;
    int pair=c+1<e->channels && lsx_pcmdsd_sdm1024_pair_supported(e->channel[c],e->channel[c+1]);
    sox_dsd_status_t status;
    if (e->channels>1)
      lsx_pcmdsd_serial_handoff(e->channel[c],e->channel[c?c-1:e->channels-1]);
    if (packed) {
      uint8_t *out=(uint8_t *)e->bits+c*ENCODE_PACKED_STRIDE;
      status=pair?(e->edge_planar?lsx_pcmdsd_sdm1024_pair_pump_packed_pair(e->channel[c],e->channel[c+1],NULL,NULL,&ni,out,&n,1):
          lsx_pcmdsd_sdm1024_pair_pump_packed(e->channel[c],e->channel[c+1],NULL,NULL,&ni,out,&n,1)):
          e->edge_planar?lsx_pcmdsd_pump_packed_pair(e->channel[c],NULL,&ni,out,&n,1):
          lsx_pcmdsd_pump_packed(e->channel[c],NULL,&ni,out,&n,1);
    } else {
      status=pair?(e->edge_planar?lsx_pcmdsd_sdm1024_pair_pump_pair(e->channel[c],e->channel[c+1],NULL,NULL,&ni,
          e->bits+c*LSX_DSD_F64_ENCODE_OUTPUT,e->bits+(c+1)*LSX_DSD_F64_ENCODE_OUTPUT,&n,1):
          lsx_pcmdsd_sdm1024_pair_pump(e->channel[c],e->channel[c+1],NULL,NULL,&ni,
          e->bits+c*LSX_DSD_F64_ENCODE_OUTPUT,e->bits+(c+1)*LSX_DSD_F64_ENCODE_OUTPUT,&n,1)):
          lsx_pcmdsd_finish(e->channel[c],e->bits+c*LSX_DSD_F64_ENCODE_OUTPUT,&n);
    }
    if (status!=SOX_DSD_DONE && status!=SOX_DSD_NEED_OUTPUT)
      return encoder_failure(e,status);
    if (c && (n!=produced || status!=rc))
      return encoder_failure(e,SOX_DSD_NUMERIC_ERROR);
    produced=n;rc=status;
    if (pair) ++c;
  }
  if ((uint64_t)produced>UINT64_MAX-e->encoded_frames)
    return encoder_failure(e,SOX_DSD_NUMERIC_ERROR);
  if (!e->team && !e->batch && !packed && !e->peak_only)
    for (frame=0;frame<produced;frame++) for (c=0;c<e->channels;c++)
      output[frame*e->channels+c]=e->bits[c*LSX_DSD_F64_ENCODE_OUTPUT+frame];
  e->encoded_frames+=produced;
  *output_frames=produced;
  if (rc==SOX_DSD_DONE) {
    if (!lsx_dsd_count_convert(e->source_frames,e->source_hz,e->native_hz,&expected) ||
        expected!=e->encoded_frames)
      return encoder_failure(e,SOX_DSD_NUMERIC_ERROR);
    e->done=true;
  }
  if (!e->team && !e->batch) publish_packed(e,packed,produced);
  return rc;
}

sox_dsd_status_t lsx_dsd_f64_encode_finish(lsx_dsd_f64_encoder *e,
    sox_sample_t *output,size_t *output_frames)
{
  return encode_finish(e,output,NULL,output_frames);
}

sox_dsd_status_t lsx_dsd_f64_encode_finish_packed(lsx_dsd_f64_encoder *e,
    sox_dsd_packed_block_t *packed,size_t *output_frames)
{
  if (!packed) return SOX_DSD_BAD_ARGUMENT;
  return encode_finish(e,NULL,packed,output_frames);
}

sox_dsd_status_t lsx_dsd_f64_encode_scan_begin(lsx_dsd_f64_encoder *e)
{
  unsigned i;
  if (!e || !e->channels || e->source_frames || e->encoded_frames ||
      e->finishing || e->done || e->error || e->peak_only)
    return SOX_DSD_BAD_ARGUMENT;
  for (i=0;i<e->channels;i++)lsx_pcmdsd_set_peak_scan(e->channel[i]);
  e->peak_only=true;
  return SOX_DSD_OK;
}
sox_dsd_status_t lsx_dsd_f64_encode_scan_peak(const lsx_dsd_f64_encoder *e,
    double *peak)
{
  unsigned i;double maximum=0.;
  if (!e || !peak || !e->peak_only || !e->done || e->error)
    return SOX_DSD_BAD_ARGUMENT;
  for (i=0;i<e->channels;i++) {
    lsx_pcmdsd_report r={0};
    if (lsx_pcmdsd_report_get(e->channel[i],&r)!=SOX_DSD_OK ||
        r.failure || r.input_frames!=e->source_frames ||
        r.committed_frames!=e->encoded_frames ||
        !isfinite(r.peak) || r.peak<0.)return SOX_DSD_NUMERIC_ERROR;
    if (r.peak>maximum)maximum=r.peak;
  }
  *peak=maximum;
  return SOX_DSD_OK;
}
static sox_dsd_status_t headroom_gain(double peak,
    const lsx_pcmdsd_profile *profile,double *gain)
{
  double ceiling,attenuation;
  if (!gain || !profile || !isfinite(peak) || peak<0. ||
      !lsx_pcmdsd_f64_profile_supported(profile))
    return SOX_DSD_BAD_ARGUMENT;
  ceiling=lsx_pcmdsd_profile_clip_ceiling(profile);
  attenuation=peak>ceiling?(ceiling*(1.-1e-12))/peak:1.;
  if (!isfinite(attenuation) || attenuation<=0. || attenuation>1.)
    return SOX_DSD_NUMERIC_ERROR;
  *gain=attenuation;
  return SOX_DSD_OK;
}
/* The rate's default profile. */
sox_dsd_status_t lsx_dsd_f64_headroom_gain(double peak,uint32_t native_hz,
    double *gain)
{
  return headroom_gain(peak,lsx_pcmdsd_f64_profile_find(native_hz),gain);
}
/* The profile the encoder actually runs; every channel must agree. */
sox_dsd_status_t lsx_dsd_f64_encode_headroom_gain(
    const lsx_dsd_f64_encoder *e,double peak,double *gain)
{
  const lsx_pcmdsd_profile *profile;
  unsigned i;
  if (!e || !e->channels) return SOX_DSD_BAD_ARGUMENT;
  profile=lsx_pcmdsd_profile_of(e->channel[0]);
  for (i=1;i<e->channels;i++)
    if (lsx_pcmdsd_profile_of(e->channel[i])!=profile)
      return SOX_DSD_BAD_ARGUMENT;
  return headroom_gain(peak,profile,gain);
}

const lsx_pcmdsd *lsx_dsd_f64_encode_channel(const lsx_dsd_f64_encoder *e,
    unsigned channel)
{
  return e && channel<e->channels ? e->channel[channel] : NULL;
}

void lsx_dsd_f64_encode_observe_admitted(lsx_dsd_f64_encoder *e,
    unsigned channel, lsx_dsd_f64_admission_observer callback, void *opaque)
{
  if (e && channel<e->channels)
    lsx_pcmdsd_observe_admitted(e->channel[channel],callback,opaque);
}

void lsx_dsd_f64_encode_destroy(lsx_dsd_f64_encoder *e)
{
  unsigned channel;
  if (!e) return;
  encode_team_destroy(e);
  lsx_dsd_f64_batch_destroy(e->batch);
  for (channel=0;channel<64;channel++)
    lsx_pcmdsd_destroy(e->channel[channel]);
  lsx_dsd_free(e->edge_planar);lsx_dsd_free(e->planar);lsx_dsd_free(e->bits);
  memset(e,0,sizeof(*e));
}

/* Phase 06B coordinator. Keep the source-matched reconstruction and the
 * certified interpolation/modulator untouched. This scheduler never stores
 * more than one bounded, complete interleaved PCM block; a partially drained
 * block always has priority over further decoder input. */
static sox_dsd_status_t transcode_error(lsx_dsd_f64_transcode *t,
    sox_dsd_status_t status)
{
  if (!t->error) t->error=status;
  return t->error;
}

void lsx_dsd_f64_transcode_destroy(lsx_dsd_f64_transcode *t)
{
  if (!t) return;
  lsx_dsd_f64_decode_destroy(&t->decoder);
  lsx_dsd_f64_encode_destroy(&t->encoder);
  lsx_dsd_f64_destroy(&t->pcm);lsx_dsd_f64_destroy(&t->reference_pcm);
  lsx_dsd_free(t->reference_decoded);lsx_dsd_free(t->reference_fifo);lsx_dsd_free(t->edge_words);
  lsx_dsd_free(t->decoded);lsx_dsd_free(t->fifo);
  memset(t,0,sizeof(*t));
}

/* Every encoder profile and SRC stage type carries the pair. The numeric-
 * zero reference decoder exists only without decoder SRC, so the decoder
 * must deliver its own intermediate rate (every implicit transcode does). */
int lsx_dsd_f64_transcode_pair_supported(uint32_t native_hz,sox_dsd_decode_profile_t profile,
    uint32_t pcm_hz,uint32_t out_hz,const char *id)
{
  const lsx_dsd_frontend_profile *front=lsx_dsd_frontend_profile_find(native_hz,(lsx_dsd_decode)profile);
  const lsx_pcmdsd_profile *enc=lsx_pcmdsd_profile_find_id(out_hz,id);
  return front && enc && pcm_hz && pcm_hz==front->intermediate_hz;
}
sox_dsd_status_t lsx_dsd_f64_transcode_init_selected(lsx_dsd_f64_transcode *t,
    const sox_dsd_decode_options_t *options, bool known, uint64_t native_frames,
    const double *gains, size_t gain_count, const unsigned *map,
    uint32_t output_hz, double reference, double attenuation,
    bool warn_clip, bool clip_error, size_t fifo_capacity,
    const char *profile_id, unsigned workers)
{
  pcm_f64_format format={0};
  sox_dsd_status_t st;
  if (!t || !options || !options->channels || options->channels>64 ||
      !fifo_capacity || fifo_capacity>LSX_DSD_F64_TRANSCODE_FIFO_MAX ||
      (gain_count && !gains) ||
      fifo_capacity>SIZE_MAX/options->channels/sizeof(double))
    return SOX_DSD_BAD_ARGUMENT;
  memset(t,0,sizeof(*t));
  t->fifo_capacity=fifo_capacity;
  t->clip_error=clip_error;
  t->adapter_volume=gain_count?gains[0]:1.;
  if (!isfinite(t->adapter_volume)) return SOX_DSD_NUMERIC_ERROR;
  t->decoded=lsx_dsd_malloc(fifo_capacity*options->channels*sizeof(double));
  t->fifo=lsx_dsd_malloc(fifo_capacity*options->channels*sizeof(double));
  if (!t->decoded || !t->fifo) goto error;
  const int pair=lsx_dsd_f64_transcode_pair_supported(options->native_hz,options->profile,
      options->output_hz,output_hz,profile_id);
  if ((pair?lsx_dsd_f64_decode_init_paired:lsx_dsd_f64_decode_init)(&t->decoder,
        options,known,native_frames)!=SOX_DSD_OK)
    goto error;
  if (pcm_f64_format_init(&format,options->output_hz,options->channels,
        known,t->decoder.pcm_expected)!=PCM_F64_OK) goto error;
  if (lsx_dsd_f64_init(&t->pcm,&format,gains,gain_count,map)!=PCM_F64_OK)
    goto error;
  if (pair) {
    const size_t words=fifo_capacity*options->channels;
    if (words>SIZE_MAX/2/sizeof(double)) goto error;
    t->reference_decoded=lsx_dsd_malloc(words*sizeof(double));
    t->reference_fifo=lsx_dsd_malloc(words*sizeof(double));
    t->edge_words=lsx_dsd_malloc(2*words*sizeof(double));
    if (!t->reference_decoded || !t->reference_fifo || !t->edge_words ||
        lsx_dsd_f64_init(&t->reference_pcm,&format,gains,gain_count,map)!=PCM_F64_OK) goto error;
  }
  st=(t->edge_words?lsx_dsd_f64_encode_init_selected_pair:lsx_dsd_f64_encode_init_selected)(&t->encoder,options->output_hz,output_hz,
      options->channels,reference,attenuation,warn_clip,profile_id,workers);
  if (st!=SOX_DSD_OK) goto error;
  return SOX_DSD_OK;
error:
  lsx_dsd_f64_transcode_destroy(t);
  return SOX_DSD_UNSUPPORTED;
}

sox_dsd_status_t lsx_dsd_f64_transcode_init(lsx_dsd_f64_transcode *t,
    const sox_dsd_decode_options_t *options,bool known,uint64_t native_frames,
    const double *gains,size_t gain_count,const unsigned *map,
    uint32_t output_hz,double reference,double attenuation,
    bool warn_clip,bool clip_error,size_t fifo_capacity)
{
  const lsx_pcmdsd_profile *profile=lsx_pcmdsd_f64_profile_find(output_hz);
  return lsx_dsd_f64_transcode_init_selected(t,options,known,native_frames,
      gains,gain_count,map,output_hz,reference,attenuation,warn_clip,clip_error,
      fifo_capacity,profile?profile->id:NULL,0);
}

/* Reconstruction adapter clipping is evaluated at the exact legacy boundary:
 * after input volume, before subsequent user gains. The single multiplication
 * here is diagnostic only; the PCM stage applies the gain exactly once. */
static sox_dsd_status_t transcode_enqueue(lsx_dsd_f64_transcode *t,
    size_t frames)
{
  size_t i,words;
  pcm_f64_progress p;
  if (t->fifo_frames || t->fifo_at || frames>t->fifo_capacity)
    return transcode_error(t,SOX_DSD_BAD_ARGUMENT);
  words=frames*t->encoder.channels; /* init has already bounded this product */
  for (i=0;i<words;i++) {
    double v=t->decoded[i]*t->adapter_volume;
    const int clip=v>=1. || v< -1.;
    if (isfinite(v) && fabs(v)>t->decoder_peak) t->decoder_peak=fabs(v);
    if (clip && t->decoder_nominal_clips!=UINT64_MAX) ++t->decoder_nominal_clips;
    if (!isfinite(v) || (clip && t->clip_error)) {
      /* Only the frames before it go on. */
      t->stop=SOX_DSD_NUMERIC_ERROR;t->excursion=clip!=0;
      t->excursion_at=t->decoder.pcm_seen-frames+i/t->encoder.channels;
      t->excursion_channel=(unsigned)(i%t->encoder.channels);
      frames=i/t->encoder.channels;words=frames*t->encoder.channels;
      if (!frames) return SOX_DSD_OK;
    }
  }
  p=lsx_dsd_f64_process(&t->pcm,(pcm_f64_input){t->decoded,frames},
      (pcm_f64_output){t->fifo,t->fifo_capacity});
  if (pcm_f64_is_failure(p.status) || p.consumed_frames!=frames ||
      p.produced_frames!=frames)
    return transcode_error(t,SOX_DSD_NUMERIC_ERROR);
  if (t->edge_words) {
    p=lsx_dsd_f64_process(&t->reference_pcm,(pcm_f64_input){t->reference_decoded,frames},
        (pcm_f64_output){t->reference_fifo,t->fifo_capacity});
    if (pcm_f64_is_failure(p.status) || p.consumed_frames!=frames || p.produced_frames!=frames)
      return transcode_error(t,SOX_DSD_NUMERIC_ERROR);
    for (i=0;i<words;++i) {t->edge_words[2*i]=t->reference_fifo[i];t->edge_words[2*i+1]=t->fifo[i];}
  }
  if (t->spool && lsx_dsd_f64_spool_append(t->spool,t->edge_words?t->edge_words:t->fifo,frames)!=PCM_F64_OK)
    return transcode_error(t,SOX_DSD_IO_ERROR);
  if (t->pcm_observer)
    t->pcm_observer(t->pcm_observer_opaque,t->fifo,frames,t->encoder.channels);
  t->fifo_generation=t->encoder.source_frames;
  t->fifo_frames=frames;
  return SOX_DSD_OK;
}

/* Submit at most one qualified encoder work step per invocation. No bits from
 * a failed cross-channel work step can reach the physical writer. */
static sox_dsd_status_t transcode_drain(lsx_dsd_f64_transcode *t,
    sox_sample_t *bits, size_t *capacity, size_t *produced)
{
  size_t used=t->fifo_frames, made=*capacity;
  sox_dsd_status_t st;
  *produced=0;
  st=lsx_dsd_f64_encode_process_owned(&t->encoder,
      t->edge_words?t->edge_words+2*t->fifo_at*t->encoder.channels:t->fifo+t->fifo_at*t->encoder.channels,&used,
      t->fifo_generation,t->fifo_at,bits,&made);
  if (st!=SOX_DSD_NEED_INPUT && st!=SOX_DSD_NEED_OUTPUT)
    return transcode_error(t,st);
  if (used>t->fifo_frames || made>*capacity || (!used && !made))
    return transcode_error(t,SOX_DSD_NUMERIC_ERROR);
  t->fifo_at+=used;t->fifo_frames-=used;
  if (!t->fifo_frames) t->fifo_at=0;
  *capacity-=made;
  *produced=made;
  return st;
}

/* Nothing waits in the FIFO and the stream stops here: the decisions that are
 * left, then the failure. 1: there is no more. */
static int transcode_stopped(lsx_dsd_f64_transcode *t,sox_sample_t *bits,
    size_t *capacity,size_t *produced)
{
  size_t made=*capacity;
  const sox_dsd_status_t st=lsx_dsd_f64_encode_flush(&t->encoder,bits,NULL,&made);
  *produced=0;
  if (st!=SOX_DSD_NEED_INPUT && st!=SOX_DSD_NEED_OUTPUT) {transcode_error(t,st);return 1;}
  *produced=made;*capacity-=made;
  if (!made && t->stop) transcode_error(t,t->stop);
  return !made;
}

sox_dsd_status_t lsx_dsd_f64_transcode_flush(lsx_dsd_f64_transcode *t,
    sox_sample_t *bits,size_t *bf)
{
  size_t cap,total=0;
  if (!t || !bf || !bits) return SOX_DSD_BAD_ARGUMENT;
  cap=*bf;*bf=0;
  while (cap && !t->error) {
    size_t made=0;
    if (t->fifo_frames) {
      transcode_drain(t,bits+total*t->encoder.channels,&cap,&made);
      total+=made;
    } else if (!t->flushed && !t->stop) {
      made=t->fifo_capacity;
      if (lsx_dsd_f64_decode_flush_ref(&t->decoder,t->decoded,
            t->edge_words?t->reference_decoded:NULL,&made)!=SOX_DSD_OK || !made) t->flushed=true;
      else transcode_enqueue(t,made);
    } else {
      const int last=transcode_stopped(t,bits+total*t->encoder.channels,&cap,&made);
      total+=made;
      if (last) break;
    }
  }
  *bf=total;
  return total || !t->error?SOX_DSD_NEED_OUTPUT:t->error;
}

void lsx_dsd_f64_transcode_capture(lsx_dsd_f64_transcode *t,
    lsx_dsd_f64_spool *spool)
{
  if (t && !t->error && !t->finishing && !t->done && !t->decoder.native_seen) {
    if (spool && (spool->channels!=t->encoder.channels*(t->edge_words?2u:1u) ||
          spool->source_hz!=t->encoder.source_hz)) transcode_error(t,SOX_DSD_BAD_ARGUMENT);
    else t->spool=spool;
  }
}

void lsx_dsd_f64_transcode_observe_pcm(lsx_dsd_f64_transcode *t,
    void (*observer)(void *, const double *, size_t, unsigned), void *opaque)
{
  if (t) {t->pcm_observer=observer;t->pcm_observer_opaque=opaque;}
}

sox_dsd_status_t lsx_dsd_f64_transcode_process(lsx_dsd_f64_transcode *t,
    const sox_sample_t *expanded, const sox_dsd_packed_block_t *packed,
    size_t start, size_t *nf, sox_sample_t *bits, size_t *bf)
{
  size_t remaining,cap,used_total=0,made_total=0;
  if (!t || !nf || !bf) return SOX_DSD_BAD_ARGUMENT;
  remaining=*nf;cap=*bf;
  *nf=*bf=0;
  if (t->error) return t->error;
  if (t->finishing || t->done) return transcode_error(t,SOX_DSD_BAD_ARGUMENT);
  if ((remaining && !expanded && !packed) || (expanded && packed) ||
      (cap && !bits)) return transcode_error(t,SOX_DSD_BAD_ARGUMENT);
  if (!cap) return SOX_DSD_NEED_OUTPUT;
  for (;;) {
    if (t->fifo_frames) {
      size_t made=0;
      sox_dsd_status_t st=transcode_drain(t,bits+made_total*t->encoder.channels,
          &cap,&made);
      /* A failure follows the decisions that this call already has. */
      if (t->error) {if (made_total) break; return t->error;}
      made_total+=made;
      if (!cap) break;
      if (t->fifo_frames) continue;
      (void)st;
    }
    if (t->stop) {
      size_t made=0;
      const int last=transcode_stopped(t,bits+made_total*t->encoder.channels,&cap,&made);
      made_total+=made;
      if (last && !made_total) return t->error;
      if (last || !cap) break;
      continue;
    }
    if (!remaining) break;
    {
      size_t used=remaining, made=t->fifo_capacity;
      /* With pairing, the one decoder also delivers its reference words. */
      double *ref=t->edge_words?t->reference_decoded:NULL;
      sox_dsd_status_t st=packed?
          lsx_dsd_f64_decode_process_packed_ref(&t->decoder,packed,start+used_total,
              &used,t->decoded,ref,&made):
          lsx_dsd_f64_decode_process_ref(&t->decoder,
              expanded+used_total*t->encoder.channels,&used,t->decoded,ref,&made);
      if (st!=SOX_DSD_NEED_INPUT && st!=SOX_DSD_NEED_OUTPUT)
        return transcode_error(t,st);
      if (used>remaining || made>t->fifo_capacity || (!used && !made))
        return transcode_error(t,SOX_DSD_NUMERIC_ERROR);
      remaining-=used;used_total+=used;
      if (made && transcode_enqueue(t,made)!=SOX_DSD_OK) return t->error;
    }
  }
  *nf=used_total;*bf=made_total;
  return cap && !t->error?SOX_DSD_NEED_INPUT:SOX_DSD_NEED_OUTPUT;
}

sox_dsd_status_t lsx_dsd_f64_transcode_finish(lsx_dsd_f64_transcode *t,
    sox_sample_t *bits,size_t *bf)
{
  size_t cap,made_total=0;
  if (!t || !bf) return SOX_DSD_BAD_ARGUMENT;
  cap=*bf;*bf=0;
  if (t->error) return t->error;
  if (t->done) return SOX_DSD_DONE;
  t->finishing=true;
  if (!cap) return SOX_DSD_NEED_OUTPUT;
  if (!bits) return transcode_error(t,SOX_DSD_BAD_ARGUMENT);
  for (;;) {
    if (t->fifo_frames) {
      size_t made=0;
      transcode_drain(t,bits+made_total*t->encoder.channels,&cap,&made);
      if (t->error) {if (made_total) break; return t->error;}
      made_total+=made;
      if (!cap) break;
      if (t->fifo_frames) continue;
    }
    if (t->stop) {
      size_t made=0;
      const int last=transcode_stopped(t,bits+made_total*t->encoder.channels,&cap,&made);
      made_total+=made;
      if (last && !made_total) return t->error;
      if (last || !cap) break;
      continue;
    }
    if (!t->decoder_done) {
      size_t made=t->fifo_capacity;
      sox_dsd_status_t st=lsx_dsd_f64_decode_finish_ref(&t->decoder,t->decoded,
          t->edge_words?t->reference_decoded:NULL,&made);
      if (st!=SOX_DSD_DONE && st!=SOX_DSD_NEED_OUTPUT)
        return transcode_error(t,st);
      if (made>t->fifo_capacity || (st==SOX_DSD_NEED_OUTPUT && !made))
        return transcode_error(t,SOX_DSD_NUMERIC_ERROR);
      if (st==SOX_DSD_DONE) t->decoder_done=true;
      if (made) {
        if (transcode_enqueue(t,made)!=SOX_DSD_OK) return t->error;
        continue;
      }
    }
    if (!t->pcm_done) {
      pcm_f64_progress p=lsx_dsd_f64_finish(&t->pcm,(pcm_f64_output){NULL,0});
      if (p.status!=PCM_F64_DONE || p.produced_frames)
        return transcode_error(t,SOX_DSD_NUMERIC_ERROR);
      if (t->edge_words) {
        p=lsx_dsd_f64_finish(&t->reference_pcm,(pcm_f64_output){NULL,0});
        if (p.status!=PCM_F64_DONE || p.produced_frames) return transcode_error(t,SOX_DSD_NUMERIC_ERROR);
      }
      t->pcm_done=true;
    }
    {
      size_t made=cap;
      sox_dsd_status_t st=lsx_dsd_f64_encode_finish(&t->encoder,
          bits+made_total*t->encoder.channels,&made);
      if (st!=SOX_DSD_DONE && st!=SOX_DSD_NEED_OUTPUT)
        return transcode_error(t,st);
      if (made>cap || (st==SOX_DSD_NEED_OUTPUT && !made))
        return transcode_error(t,SOX_DSD_NUMERIC_ERROR);
      made_total+=made;
      if (t->encoder.source_frames!=t->pcm.output_frames && st==SOX_DSD_DONE)
        return transcode_error(t,SOX_DSD_NUMERIC_ERROR);
      if (st==SOX_DSD_DONE) {
        t->done=true;*bf=made_total;return SOX_DSD_DONE;
      }
      break;
    }
  }
  *bf=made_total;
  return SOX_DSD_NEED_OUTPUT;
}
