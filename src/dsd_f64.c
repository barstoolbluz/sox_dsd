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
#include <stdlib.h>
#include <string.h>
#include <math.h>
#if defined(LSX_W7_EXPERIMENTAL_FRONTEND) && defined(HAVE_OPENMP) && defined(__linux__)
#include <stdatomic.h>
#include <sched.h>
#include <pthread.h>
#endif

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

/* W6A: experimental complete-channel predictive step. The caller owns
 * all encoder counters and publication. Snapshot only at quiescence. */
#if defined(LSX_W7_EXPERIMENTAL_FRONTEND) && defined(HAVE_OPENMP) && defined(__linux__)
#define PREDICTIVE_CHECKPOINT_BUDGET (16u*1024u*1024u)
struct lsx_dsd_f64_predictive {
  cpu_set_t allowed;
  lsx_pcmdsd_predictive_checkpoint *before;
  int pair;
};
static void predictive_destroy(struct lsx_dsd_f64_predictive *p)
{if (p) {lsx_pcmdsd_predictive_checkpoint_destroy(p->before);lsx_dsd_free(p);}}
/* One startup/resource authority for the two qualification arrangements.
 * Actual team and worker admission still happens before each DSP step. */
static int frontend_mask(cpu_set_t *allowed,unsigned minimum,unsigned maximum)
{
  cpu_set_t seen;int c,core,n,count;char path[128];FILE *f;
  if (sched_getaffinity(0,sizeof(*allowed),allowed)) return 0;
  count=CPU_COUNT(allowed);
  if (count<(int)minimum || count>(int)maximum || (count!=2 && count!=4)) return 0;
  CPU_ZERO(&seen);
  for (c=0;c<CPU_SETSIZE;++c) if (CPU_ISSET(c,allowed)) {
    snprintf(path,sizeof(path),"/sys/devices/system/cpu/cpu%d/topology/thread_siblings_list",c);
    f=fopen(path,"r");if (!f) return 0;
    n=fscanf(f,"%d",&core);fclose(f);
    if (n!=1 || core<0 || core>=CPU_SETSIZE || CPU_ISSET(core,&seen)) return 0;
    CPU_SET(core,&seen);
  }
  return 1;
}
static int frontend_start_ready(const lsx_dsd_f64_encoder *e)
{
  return e && !e->frontend_selected && !e->predictive && !e->fast_batch &&
      e->channels==2 && !e->peak_only && !e->source_frames && !e->encoded_frames &&
      !e->finishing && !e->done && !e->error && !e->owned_frames &&
      sox_globals.use_threads && omp_get_level()==0 && omp_get_max_threads()>=2 &&
      omp_get_thread_limit()>=2;
}
static int predictive_thread_ready(const lsx_dsd_f64_encoder *e,unsigned lane,cpu_set_t *mask)
{
  cpu_set_t subset;
  if (sched_getaffinity(0,sizeof(*mask),mask) || !CPU_COUNT(mask) ||
      pcm_f64_check_dsp_env()!=PCM_F64_OK) return 0;
  CPU_AND(&subset,mask,&e->predictive->allowed);
  return CPU_EQUAL(mask,&subset) && (!e->predictive->pair ||
      lsx_pcmdsd_sdm12_pair_ready(e->channel[lane]));
}
typedef struct {size_t used,made;sox_dsd_status_t status;} predictive_step;
/* Returns zero only before either lane executes. After execution every
 * status, including a failure, is authoritative; never retry it. */
static int predictive_parallel(lsx_dsd_f64_encoder *e,size_t at,size_t available,
    size_t capacity,int finish,int packed,size_t *used,size_t *made,sox_dsd_status_t *rc)
{
  struct lsx_dsd_f64_predictive *p=e->predictive;
  predictive_step result[2];cpu_set_t mask[2];int ok[2]={0,0},run=0;
  size_t bytes;
  if (!p || e->channels!=2 || e->peak_only || !sox_globals.use_threads ||
      omp_get_level()!=0 || omp_get_max_threads()<2 || omp_get_thread_limit()<2 ||
      !lsx_pcmdsd_predictive_safe(e->channel[0]) || !lsx_pcmdsd_predictive_safe(e->channel[1]) ||
      (lsx_pcmdsd_predictive_pending(e->channel[0])>=capacity &&
       lsx_pcmdsd_predictive_pending(e->channel[1])>=capacity) ||
      (!finish && !lsx_pcmdsd_predictive_may_plan(e->channel[0],available) &&
       !lsx_pcmdsd_predictive_may_plan(e->channel[1],available))) return 0;
  /* All source admission and caller FP checks preceded the team. */
  #pragma omp parallel num_threads(2) shared(ok,run,mask,result)
  {
    unsigned lane=(unsigned)omp_get_thread_num();
    if (omp_get_num_threads()==2) ok[lane]=predictive_thread_ready(e,lane,&mask[lane]);
    #pragma omp barrier
    #pragma omp single
    {
      if (ok[0] && ok[1]) {
        cpu_set_t overlap;CPU_AND(&overlap,&mask[0],&mask[1]);
        /* A union of two CPUs does not exclude both lanes sharing one.
         * The startup mask has one logical CPU per physical core. */
        if (!CPU_COUNT(&overlap))
          run=lsx_pcmdsd_predictive_save(e->channel[1],&p->before,PREDICTIVE_CHECKPOINT_BUDGET);
      }
    }
    if (run) {
      predictive_step *r=&result[lane];
      const double *in=finish || !e->planar?NULL:e->planar+lane*LSX_DSD_F64_ENCODE_INPUT+at;
      const lsx_rate_pair *edges=finish || !e->edge_planar?NULL:e->edge_planar+lane*LSX_DSD_F64_ENCODE_INPUT+at;
      r->used=available;r->made=capacity;
      if (p->pair) lsx_pcmdsd_sdm12_pair_active(e->channel[lane],1);
      if (packed) r->status=e->edge_planar?lsx_pcmdsd_pump_packed_pair(e->channel[lane],edges,&r->used,
          (uint8_t *)e->bits+lane*ENCODE_PACKED_STRIDE,&r->made,finish):
          lsx_pcmdsd_pump_packed(e->channel[lane],in,&r->used,
          (uint8_t *)e->bits+lane*ENCODE_PACKED_STRIDE,&r->made,finish);
      else if (finish) r->status=lsx_pcmdsd_finish(e->channel[lane],
          e->bits+lane*LSX_DSD_F64_ENCODE_OUTPUT,&r->made);
      else r->status=e->edge_planar?lsx_pcmdsd_process_pair(e->channel[lane],edges,&r->used,
          e->bits+lane*LSX_DSD_F64_ENCODE_OUTPUT,&r->made):
          lsx_pcmdsd_process(e->channel[lane],in,&r->used,
          e->bits+lane*LSX_DSD_F64_ENCODE_OUTPUT,&r->made);
      if (p->pair) lsx_pcmdsd_sdm12_pair_active(e->channel[lane],0);
    }
  }
  bytes=lsx_pcmdsd_predictive_checkpoint_bytes(p->before);
  if (bytes>e->predictive_peak_checkpoint_bytes) e->predictive_peak_checkpoint_bytes=bytes;
  if (!run) {
    if (e->predictive_refusals<UINT64_MAX) ++e->predictive_refusals;
    predictive_destroy(p);e->predictive=NULL;
    if (pcm_f64_check_dsp_env()!=PCM_F64_OK) {
      *rc=encoder_failure(e,SOX_DSD_UNSUPPORTED);return 1;
    }
    return 0;
  }
  if (e->predictive_steps<UINT64_MAX) ++e->predictive_steps;
  for (unsigned lane=0;lane<2;++lane) {
    predictive_step *r=&result[lane];
    sox_dsd_status_t error=SOX_DSD_OK;
    if (r->status!=SOX_DSD_NEED_OUTPUT && r->status!=(finish?SOX_DSD_DONE:SOX_DSD_NEED_INPUT)) error=r->status;
    else if (lane && (r->made!=*made || (finish?r->status!=*rc:r->used!=*used))) error=SOX_DSD_NUMERIC_ERROR;
    if (error!=SOX_DSD_OK) {
      if (!lane) {
        if (!lsx_pcmdsd_predictive_restore(e->channel[1],p->before)) error=SOX_DSD_NUMERIC_ERROR;
        else if (e->predictive_restores<UINT64_MAX) ++e->predictive_restores;
      }
      *rc=encoder_failure(e,error);return 1;
    }
    *used=r->used;*made=r->made;*rc=r->status;
  }
  return 1;
}
#endif
#if defined(LSX_W7_EXPERIMENTAL_FRONTEND) && defined(HAVE_OPENMP) && defined(__linux__)
static int start_predictive(lsx_dsd_f64_encoder *e,const cpu_set_t *allowed)
{
  struct lsx_dsd_f64_predictive *p;
  const lsx_pcmdsd_profile *a,*b;
  a=lsx_pcmdsd_profile_of(e->channel[0]);b=lsx_pcmdsd_profile_of(e->channel[1]);
  if (!a || a!=b || a->native_hz!=2822400u || (!a->sdm7 && !a->sdm12)) return 0;
  p=lsx_dsd_calloc(1,sizeof(*p));if (!p) return 0;
  p->allowed=*allowed;
  if (a->sdm12) p->pair=lsx_pcmdsd_prepare_sdm12_pair(e->channel[0],e->channel[1]);
  if (!lsx_pcmdsd_predictive_safe(e->channel[0]) || !lsx_pcmdsd_predictive_safe(e->channel[1])) {lsx_dsd_free(p);return 0;}
  e->predictive=p;return 1;
}
#endif

/* The immutable source-block contract is shared by serial and batched
 * execution. Called only by the coordinator, before either lane advances. */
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
    for (frame=0;frame<available;frame++) for (c=0;c<e->channels;c++) {
      pcm_f64_word_class kind;
      const double *word=input+(frame*e->channels+c)*(e->edge_planar?2:1);
      if (pcm_f64_classify(word,&kind)!=PCM_F64_OK || kind!=PCM_F64_WORD_FINITE)
        return encoder_failure(e,SOX_DSD_NUMERIC_ERROR);
      if (e->edge_planar) {
        if (pcm_f64_classify(word+1,&kind)!=PCM_F64_OK || kind!=PCM_F64_WORD_FINITE)
          return encoder_failure(e,SOX_DSD_NUMERIC_ERROR);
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
  if (available>LSX_DSD_F64_ENCODE_INPUT) available=LSX_DSD_F64_ENCODE_INPUT;
  if (capacity>LSX_DSD_F64_ENCODE_OUTPUT) capacity=LSX_DSD_F64_ENCODE_OUTPUT;
  if ((uint64_t)available>UINT64_MAX-e->source_frames)
    return encoder_failure(e,SOX_DSD_NUMERIC_ERROR);
  rc=encoder_admit(e,input,available,owned,generation,offset,&at);
  if (rc!=SOX_DSD_OK) return rc;
#if defined(LSX_W7_EXPERIMENTAL_FRONTEND) && defined(HAVE_OPENMP) && defined(__linux__)
  if (predictive_parallel(e,at,available,capacity,0,packed!=NULL,&used,&produced,&rc)) {
    if (rc!=SOX_DSD_NEED_INPUT && rc!=SOX_DSD_NEED_OUTPUT) return rc;
  } else
#endif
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

/* W6A R11 bounded complete-channel donor, adapted to W3 retained input
 * and W4 packed publication. Only the caller's ordered logical result is
 * authoritative; channel one's unaccepted suffix is restored after join. */
#define FAST_BATCH_STEPS 64u
#define FAST_BATCH_CHECKPOINT_BUDGET (16u*1024u*1024u)
#if defined(LSX_W7_EXPERIMENTAL_FRONTEND) && defined(HAVE_OPENMP) && defined(__linux__)
#define FAST_BATCH_DONE 0x80000000u
typedef struct {
  size_t used,made;
  sox_dsd_status_t status;
  uint8_t bits[ENCODE_PACKED_STRIDE];
} fast_step;
struct lsx_dsd_f64_fast_batch {
  lsx_pcmdsd_fast_checkpoint *before[FAST_BATCH_STEPS];
  fast_step step[FAST_BATCH_STEPS];
  unsigned executed;
  size_t held;
  cpu_set_t allowed;
  pthread_mutex_t mutex;
  pthread_cond_t cond;
  atomic_uint progress;
  atomic_bool stop,waiting;
};
static void fast_batch_destroy(struct lsx_dsd_f64_fast_batch *b)
{
  unsigned i;
  if (!b) return;
  for (i=0;i<FAST_BATCH_STEPS;++i) lsx_pcmdsd_fast_checkpoint_destroy(b->before[i]);
  pthread_cond_destroy(&b->cond);pthread_mutex_destroy(&b->mutex);lsx_dsd_free(b);
}
static int fast_thread_mask(const struct lsx_dsd_f64_fast_batch *b,cpu_set_t *mask)
{
  cpu_set_t intersection;
  if (sched_getaffinity(0,sizeof(*mask),mask)) return 0;
  CPU_AND(&intersection,mask,&b->allowed);
  return CPU_COUNT(mask)>0 && CPU_EQUAL(&intersection,mask);
}
static int fast_save(lsx_dsd_f64_encoder *e,unsigned i)
{
  struct lsx_dsd_f64_fast_batch *b=e->fast_batch;
  size_t old=lsx_pcmdsd_fast_checkpoint_bytes(b->before[i]);
  int ok;
  if (old>b->held || b->held>FAST_BATCH_CHECKPOINT_BUDGET) return 0;
  ok=lsx_pcmdsd_fast_save(e->channel[1],&b->before[i],i?b->before[i-1]:NULL,
      FAST_BATCH_CHECKPOINT_BUDGET-(b->held-old));
  b->held=b->held-old+lsx_pcmdsd_fast_checkpoint_bytes(b->before[i]);
  return ok && b->held<=FAST_BATCH_CHECKPOINT_BUDGET;
}
/* Store the ready watermark before waking a parked consumer. Seq-cst for
 * the two waiter/watermark checks prevents a lost wake between the consumer's
 * last check and condition wait. Ordinary ready-path loads remain acquire. */
static void fast_ready(struct lsx_dsd_f64_fast_batch *b,unsigned v)
{
  atomic_store_explicit(&b->progress,v,memory_order_seq_cst);
  if (atomic_load_explicit(&b->waiting,memory_order_seq_cst)) {
    pthread_mutex_lock(&b->mutex);pthread_cond_signal(&b->cond);pthread_mutex_unlock(&b->mutex);
  }
}
static int fast_ready_for(unsigned v,unsigned i)
{return (v&~FAST_BATCH_DONE)>i || (v&FAST_BATCH_DONE);}
static unsigned fast_wait(struct lsx_dsd_f64_fast_batch *b,unsigned i)
{
  unsigned v,spin;
  for (spin=0;spin<128;++spin) {
    v=atomic_load_explicit(&b->progress,memory_order_acquire);
    if (fast_ready_for(v,i)) return v;
#if defined(__x86_64__) || defined(__i386__)
    __builtin_ia32_pause();
#endif
  }
  pthread_mutex_lock(&b->mutex);
  atomic_store_explicit(&b->waiting,true,memory_order_seq_cst);
  while (!fast_ready_for(v=atomic_load_explicit(&b->progress,memory_order_seq_cst),i))
    pthread_cond_wait(&b->cond,&b->mutex);
  atomic_store_explicit(&b->waiting,false,memory_order_seq_cst);
  pthread_mutex_unlock(&b->mutex);
  return v;
}
static void fast_run_channel(lsx_dsd_f64_encoder *e,unsigned ch,size_t offset,
    size_t available,fast_step *r)
{
  r->used=available;r->made=LSX_DSD_F64_ENCODE_OUTPUT;
  r->status=e->edge_planar?lsx_pcmdsd_pump_packed_pair(e->channel[ch],
      e->edge_planar+ch*LSX_DSD_F64_ENCODE_INPUT+offset,&r->used,r->bits,&r->made,0):
      lsx_pcmdsd_pump_packed(e->channel[ch],
      e->planar+ch*LSX_DSD_F64_ENCODE_INPUT+offset,&r->used,r->bits,&r->made,0);
}
static int fast_ok(sox_dsd_status_t status)
{return status==SOX_DSD_NEED_INPUT || status==SOX_DSD_NEED_OUTPUT;}
static void fast_worker(lsx_dsd_f64_encoder *e,size_t frames,size_t start)
{
  struct lsx_dsd_f64_fast_batch *b=e->fast_batch;
  size_t at=0;unsigned i;
  for (i=0;i<FAST_BATCH_STEPS && at<frames &&
      !atomic_load_explicit(&b->stop,memory_order_acquire);++i) {
    fast_step *r=&b->step[i];
    /* Slot zero was independently reserved before launching the team. */
    if (pcm_f64_check_dsp_env()!=PCM_F64_OK || (i && !fast_save(e,i))) break;
    fast_run_channel(e,1,start+at,frames-at,r);
    ++b->executed;fast_ready(b,b->executed);
    if (!fast_ok(r->status) || r->used>frames-at ||
        r->made>LSX_DSD_F64_ENCODE_OUTPUT || (!r->used && !r->made)) break;
    at+=r->used;
  }
  fast_ready(b,b->executed|FAST_BATCH_DONE);
}
static lsx_dsd_f64_batch_result fast_primary(lsx_dsd_f64_encoder *e,
    size_t frames,size_t start,size_t *at,lsx_dsd_f64_batch_publish publish,
    void *opaque,sox_dsd_status_t *error,unsigned *keep)
{
  struct lsx_dsd_f64_fast_batch *b=e->fast_batch;
  unsigned i;
  for (i=0;i<FAST_BATCH_STEPS && *at<frames;++i) {
    fast_step x,y,*r;sox_dsd_packed_block_t packed;
    size_t available=frames-*at;
    unsigned ready;bool handback=false;
    /* The original caller FP check remains authoritative for every call. */
    if (pcm_f64_check_dsp_env()!=PCM_F64_OK) {
      *error=encoder_failure(e,SOX_DSD_UNSUPPORTED);return LSX_DSD_BATCH_DSP_ERROR;
    }
    fast_run_channel(e,0,start+*at,available,&x);
    if (!fast_ok(x.status)) {
      *error=encoder_failure(e,x.status);return LSX_DSD_BATCH_DSP_ERROR;
    }
    ready=fast_wait(b,i);
    if ((ready&~FAST_BATCH_DONE)<=i) {
      /* Worker released all access before DONE. Reexecute no committed
       * call; the original serial next channel is still at its boundary. */
      if (!(ready&FAST_BATCH_DONE) || b->executed!=i) {
        /* No confirmed handback: do not touch lane 1 or publish this step.
         * The caller requests stop and joins the team before settlement. */
        *error=encoder_failure(e,SOX_DSD_NUMERIC_ERROR);
        return LSX_DSD_BATCH_DSP_ERROR;
      }
      fast_run_channel(e,1,start+*at,available,&y);r=&y;handback=true;
      ++e->batch_handbacks;
    } else {r=&b->step[i];*keep=i+1;}
    if (!fast_ok(r->status)) {
      *error=encoder_failure(e,r->status);return LSX_DSD_BATCH_DSP_ERROR;
    }
    if (r->used!=x.used || r->made!=x.made || x.used>available ||
        x.made>LSX_DSD_F64_ENCODE_OUTPUT ||
        x.made>UINT64_MAX-e->encoded_frames) {
      *error=encoder_failure(e,SOX_DSD_NUMERIC_ERROR);return LSX_DSD_BATCH_DSP_ERROR;
    }
    memcpy((uint8_t *)e->bits,x.bits,ENCODE_PACKED_STRIDE);
    memcpy((uint8_t *)e->bits+ENCODE_PACKED_STRIDE,r->bits,ENCODE_PACKED_STRIDE);
    *at+=x.used;e->source_frames+=x.used;e->encoded_frames+=x.made;
    e->owned_at+=x.used;
    if (e->owned_at==e->owned_frames) e->owned_frames=e->owned_at=0;
    ++e->batch_accepted_steps;
    sox_dsd_packed_block_init(&packed);publish_packed(e,&packed,x.made);
    if (!publish(opaque,&packed,x.made,x.used) || (!x.used && !x.made))
      return LSX_DSD_BATCH_STOP;
    if (handback) break;
  }
  return LSX_DSD_BATCH_PROGRESS;
}
/* Only call after the team has joined. Isolated for fault qualification;
 * no production entrypoint or additional runtime control. */
static lsx_dsd_f64_batch_result fast_settle(lsx_dsd_f64_encoder *e,
    struct lsx_dsd_f64_fast_batch *b,unsigned keep,size_t at,
    uint64_t handbacks_before,size_t *frames,sox_dsd_status_t *error,
    lsx_dsd_f64_batch_result result)
{
  e->batch_worker_steps+=b->executed;
  if (keep>b->executed) {
    /* Team has joined. No verified checkpoint can repair this history. */
    *error=encoder_failure(e,SOX_DSD_NUMERIC_ERROR);
    fast_batch_destroy(b);e->fast_batch=NULL;
    *frames=at;return LSX_DSD_BATCH_DSP_ERROR;
  }
  if (keep<b->executed) {
    if (!lsx_pcmdsd_fast_restore(e->channel[1],b->before[keep])) {
      *error=encoder_failure(e,SOX_DSD_NUMERIC_ERROR);result=LSX_DSD_BATCH_DSP_ERROR;
    }
    /* Restoring exchanges live FIFO storage. Drop scratch now rather than
     * retaining a potentially enlarged allocation past the explicit cap. */
    fast_batch_destroy(b);e->fast_batch=NULL;
  } else if (e->batch_handbacks!=handbacks_before) {
    /* A resource/worker-environment shortfall is a one-way fallback for
     * the experimental job, not an adaptive mode tuner. */
    fast_batch_destroy(b);e->fast_batch=NULL;
  }
  *frames=at;return result;
}
#endif

#if defined(LSX_W7_EXPERIMENTAL_FRONTEND) && defined(HAVE_OPENMP) && defined(__linux__)
static int start_fast_batch(lsx_dsd_f64_encoder *e,const cpu_set_t *allowed)
{
  struct lsx_dsd_f64_fast_batch *b;
  if (!lsx_pcmdsd_fast_batch_supported(e->channel[0]) ||
      !lsx_pcmdsd_fast_batch_supported(e->channel[1])) return 0;
  b=lsx_dsd_calloc(1,sizeof(*b));if (!b) return 0;
  if (pthread_mutex_init(&b->mutex,NULL)) {lsx_dsd_free(b);return 0;}
  if (pthread_cond_init(&b->cond,NULL)) {pthread_mutex_destroy(&b->mutex);lsx_dsd_free(b);return 0;}
  b->allowed=*allowed;e->fast_batch=b;return 1;
}
#endif

/* W7 qualification only: no production default is authorized. Both private
 * test entrypoints and the CLI use this same selector. Once a mode begins,
 * abandonment is one-way for the job, even before the first accepted word. */
static int frontend_enable(lsx_dsd_f64_encoder *e,int requested)
{
#if defined(LSX_W7_EXPERIMENTAL_FRONTEND) && defined(HAVE_OPENMP) && defined(__linux__)
  cpu_set_t allowed;
  const lsx_pcmdsd_profile *a,*b;
  int mode=0;
  if (!frontend_start_ready(e)) return 0;
  a=lsx_pcmdsd_profile_of(e->channel[0]);b=lsx_pcmdsd_profile_of(e->channel[1]);
  if (!a || a!=b) return 0;
  if ((!requested || requested==1) && lsx_pcmdsd_fast_batch_supported(e->channel[0]) &&
      lsx_pcmdsd_fast_batch_supported(e->channel[1])) {
    if (frontend_mask(&allowed,2,2) && start_fast_batch(e,&allowed)) mode=1;
  } else if ((!requested || requested==2) && a->native_hz==2822400u && (a->sdm7 || a->sdm12)) {
    if (frontend_mask(&allowed,2,4) && start_predictive(e,&allowed)) mode=2;
  }
  if (mode) e->frontend_selected=mode;
  return mode;
#else
  (void)e;(void)requested;return 0;
#endif
}
int lsx_dsd_f64_enable_frontend(lsx_dsd_f64_encoder *e)
{return frontend_enable(e,0);}
int lsx_dsd_f64_enable_fast_batch(lsx_dsd_f64_encoder *e)
{return frontend_enable(e,1)==1;}
int lsx_dsd_f64_enable_predictive(lsx_dsd_f64_encoder *e)
{return frontend_enable(e,2)==2;}

lsx_dsd_f64_batch_result lsx_dsd_f64_encode_batch(lsx_dsd_f64_encoder *e,
    const double *input,size_t *frames,uint64_t generation,size_t offset,
    lsx_dsd_f64_batch_publish publish,void *opaque,sox_dsd_status_t *error)
{
#if defined(LSX_W7_EXPERIMENTAL_FRONTEND) && defined(HAVE_OPENMP) && defined(__linux__)
  struct lsx_dsd_f64_fast_batch *b;
  size_t n,at=0,start=0;unsigned keep=0;
  uint64_t handbacks_before;
  int rejected=0;cpu_set_t masks[2],both,overlap;
  sox_dsd_status_t admission=SOX_DSD_OK;
  lsx_dsd_f64_batch_result result=LSX_DSD_BATCH_DECLINED;
  if (!e || !(b=e->fast_batch) || !input || !frames || !publish || !error ||
      e->channels!=2 || e->peak_only || e->error || e->finishing || e->done ||
      !sox_globals.use_threads || omp_get_level()!=0 || pcm_f64_check_dsp_env()!=PCM_F64_OK ||
      !lsx_pcmdsd_fast_batch_supported(e->channel[0]) ||
      !lsx_pcmdsd_fast_batch_supported(e->channel[1])) return result;
  n=*frames;
  if (!n || n>LSX_DSD_F64_ENCODE_INPUT || n>UINT64_MAX-e->source_frames ||
      FAST_BATCH_STEPS*LSX_DSD_F64_ENCODE_OUTPUT>UINT64_MAX-e->encoded_frames)
    return result;
  if (!fast_save(e,0)) {
    fast_batch_destroy(b);e->fast_batch=NULL;return result;
  }
  handbacks_before=e->batch_handbacks;
  b->executed=0;atomic_init(&b->progress,0);atomic_init(&b->stop,false);atomic_init(&b->waiting,false);
  #pragma omp parallel num_threads(2) shared(rejected,masks,both,admission,start,result,at,keep)
  {
    int lane=omp_get_thread_num();
    if (omp_get_num_threads()!=2 || pcm_f64_check_dsp_env()!=PCM_F64_OK ||
        !fast_thread_mask(b,&masks[lane])) {
      #pragma omp atomic write
      rejected=1;
    }
    #pragma omp barrier
    if (!lane && !rejected) {
      CPU_OR(&both,&masks[0],&masks[1]);
      CPU_AND(&overlap,&masks[0],&masks[1]);
      if (!CPU_EQUAL(&both,&b->allowed) || CPU_COUNT(&overlap)) rejected=1;
      else admission=encoder_admit(e,input,n,true,generation,offset,&start);
    }
    #pragma omp barrier
    if (!rejected && admission==SOX_DSD_OK) {
      if (!lane) {
        ++e->batch_calls;
        result=fast_primary(e,n,start,&at,publish,opaque,error,&keep);
        atomic_store_explicit(&b->stop,true,memory_order_release);
      } else fast_worker(e,n,start);
    }
  }
  if (b->held>e->batch_peak_checkpoint_bytes) e->batch_peak_checkpoint_bytes=b->held;
  if (rejected) {fast_batch_destroy(b);e->fast_batch=NULL;return result;}
  if (admission!=SOX_DSD_OK) {*error=admission;*frames=0;return LSX_DSD_BATCH_DSP_ERROR;}
  return fast_settle(e,b,keep,at,handbacks_before,frames,error,result);
#else
  (void)e;(void)input;(void)frames;(void)generation;(void)offset;(void)publish;(void)opaque;(void)error;
  return LSX_DSD_BATCH_DECLINED;
#endif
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
  if (capacity>LSX_DSD_F64_ENCODE_OUTPUT) capacity=LSX_DSD_F64_ENCODE_OUTPUT;
#if defined(LSX_W7_EXPERIMENTAL_FRONTEND) && defined(HAVE_OPENMP) && defined(__linux__)
  {
    size_t ignored=0;
    if (predictive_parallel(e,0,0,capacity,1,packed!=NULL,&ignored,&produced,&rc)) {
      if (rc!=SOX_DSD_DONE && rc!=SOX_DSD_NEED_OUTPUT) return rc;
    } else
#endif
  for (c=0;c<e->channels;c++) {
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
#if defined(LSX_W7_EXPERIMENTAL_FRONTEND) && defined(HAVE_OPENMP) && defined(__linux__)
  }
#endif
  if ((uint64_t)produced>UINT64_MAX-e->encoded_frames)
    return encoder_failure(e,SOX_DSD_NUMERIC_ERROR);
  if (!packed && !e->peak_only)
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
  publish_packed(e,packed,produced);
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
#if defined(LSX_W7_EXPERIMENTAL_FRONTEND) && defined(HAVE_OPENMP) && defined(__linux__)
  fast_batch_destroy(e->fast_batch);
  predictive_destroy(e->predictive);
#endif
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
  lsx_dsd_f64_decode_destroy(&t->reference_decoder);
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
  if (lsx_dsd_f64_decode_init(&t->decoder,options,known,native_frames)!=SOX_DSD_OK)
    goto error;
  if (pcm_f64_format_init(&format,options->output_hz,options->channels,
        known,t->decoder.pcm_expected)!=PCM_F64_OK) goto error;
  if (lsx_dsd_f64_init(&t->pcm,&format,gains,gain_count,map)!=PCM_F64_OK)
    goto error;
  if (lsx_dsd_f64_transcode_pair_supported(options->native_hz,options->profile,
        options->output_hz,output_hz,profile_id)) {
    const size_t words=fifo_capacity*options->channels;
    if (words>SIZE_MAX/2/sizeof(double)) goto error;
    t->reference_decoded=lsx_dsd_malloc(words*sizeof(double));
    t->reference_fifo=lsx_dsd_malloc(words*sizeof(double));
    t->edge_words=lsx_dsd_malloc(2*words*sizeof(double));
    if (!t->reference_decoded || !t->reference_fifo || !t->edge_words ||
        lsx_dsd_f64_decode_init(&t->reference_decoder,options,known,native_frames)!=SOX_DSD_OK ||
        lsx_dsd_decoder_reference_boundary(t->reference_decoder.api)!=SOX_DSD_OK ||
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
    if (!isfinite(v)) return transcode_error(t,SOX_DSD_NUMERIC_ERROR);
    if (fabs(v)>t->decoder_peak) t->decoder_peak=fabs(v);
    if (v>=1. || v< -1.) {
      if (t->decoder_nominal_clips!=UINT64_MAX) ++t->decoder_nominal_clips;
      if (t->clip_error) return transcode_error(t,SOX_DSD_NUMERIC_ERROR);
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
      if (t->error) return t->error;
      made_total+=made;
      if (!cap) break;
      if (t->fifo_frames) continue;
      (void)st;
    }
    if (!remaining) break;
    {
      size_t used=remaining, made=t->fifo_capacity;
      sox_dsd_status_t st=packed?
          lsx_dsd_f64_decode_process_packed(&t->decoder,packed,start+used_total,
              &used,t->decoded,&made):
          lsx_dsd_f64_decode_process(&t->decoder,
              expanded+used_total*t->encoder.channels,&used,t->decoded,&made);
      if (st!=SOX_DSD_NEED_INPUT && st!=SOX_DSD_NEED_OUTPUT)
        return transcode_error(t,st);
      if (used>remaining || made>t->fifo_capacity || (!used && !made))
        return transcode_error(t,SOX_DSD_NUMERIC_ERROR);
      if (t->edge_words) {
        size_t ru=remaining,rm=t->fifo_capacity;
        sox_dsd_status_t rs=packed?
            lsx_dsd_f64_decode_process_packed(&t->reference_decoder,packed,start+used_total,&ru,t->reference_decoded,&rm):
            lsx_dsd_f64_decode_process(&t->reference_decoder,expanded+used_total*t->encoder.channels,&ru,t->reference_decoded,&rm);
        if (rs!=st || ru!=used || rm!=made) return transcode_error(t,SOX_DSD_NUMERIC_ERROR);
      }
      remaining-=used;used_total+=used;
      if (made && transcode_enqueue(t,made)!=SOX_DSD_OK) return t->error;
    }
  }
  *nf=used_total;*bf=made_total;
  return cap?SOX_DSD_NEED_INPUT:SOX_DSD_NEED_OUTPUT;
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
      if (t->error) return t->error;
      made_total+=made;
      if (!cap) break;
      if (t->fifo_frames) continue;
    }
    if (!t->decoder_done) {
      size_t made=t->fifo_capacity;
      sox_dsd_status_t st=lsx_dsd_f64_decode_finish(&t->decoder,t->decoded,&made);
      if (st!=SOX_DSD_DONE && st!=SOX_DSD_NEED_OUTPUT)
        return transcode_error(t,st);
      if (made>t->fifo_capacity || (st==SOX_DSD_NEED_OUTPUT && !made))
        return transcode_error(t,SOX_DSD_NUMERIC_ERROR);
      if (t->edge_words) {
        size_t rm=t->fifo_capacity;
        sox_dsd_status_t rs=lsx_dsd_f64_decode_finish(&t->reference_decoder,t->reference_decoded,&rm);
        if (rs!=st || rm!=made) return transcode_error(t,SOX_DSD_NUMERIC_ERROR);
      }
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
