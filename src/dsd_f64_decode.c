/* Phase 05B: checked count and EOF wrapper for the qualified public decoder.
 * Keep all reconstruction/SRC arithmetic and channel synchronization in
 * sox_dsd_decoder_*; do not alter sample phase or finite tail accounting. */
#ifdef HAVE_CONFIG_H
#include "soxconfig.h"
#endif
#include "sox_i.h"
#include "dsd_f64_decode.h"
#include "dsd.h"
#include "dsd_decode.h"
#include "dsd_packed.h"
#include "dsd_team.h"
#include <inttypes.h>
#include <stdint.h>
#include <string.h>

static sox_dsd_status_t latch(lsx_dsd_f64_decode *d,sox_dsd_status_t st)
{
  if (d && !d->error) d->error=st;
  return d ? d->error : st;
}

static sox_dsd_status_t decode_init(lsx_dsd_f64_decode *d,
    const sox_dsd_decode_options_t *o,int known,uint64_t frames,int paired)
{
  if (!d || !o) return SOX_DSD_BAD_ARGUMENT;
  memset(d,0,sizeof(*d));
  d->options=*o;d->paired=paired;
  d->length_known=!!known;
  if (known) {
    d->native_expected=frames;
    if (!lsx_dsd_count_convert(frames,o->native_hz,o->output_hz,
          &d->pcm_expected)) return latch(d,SOX_DSD_NUMERIC_ERROR);
  }
  {
    const uint64_t before=lsx_dsd_memory_used();
    sox_dsd_status_t st=(paired?lsx_dsd_decoder_create_paired:sox_dsd_decoder_create)(o,&d->api);
    d->charge=lsx_dsd_memory_used()-before;
    return st==SOX_DSD_OK?st:latch(d,st);
  }
}

/* Threaded decoder: one single-channel decoder per channel, as the ordinary
 * effect graph runs them. Every channel sees the same input counts, so all
 * run in lock step and give the words of the multichannel decoder. The
 * coordinator packs native decisions into a planar batch and interleaves
 * finished PCM; one round of one task per channel runs in between. */
#define TEAM_NATIVE 65536u            /* native decisions per channel and round */
#define TEAM_SPARE 4096u              /* PCM frames for late SRC blocks */
typedef struct {
  sox_dsd_decoder_t *api;
  size_t used,made;
  sox_dsd_status_t status;
  char apart[64];
} decode_lane;
struct lsx_dsd_f64_decode_team {
  lsx_dsd_team *team;
  lsx_dsd_team_job job;
  unsigned channels,stage,out_w,paired;
  size_t capacity;                    /* PCM frames per round */
  uint8_t *in[2];                     /* planar, MSB first */
  size_t in_n[2],in_at;
  double *out[2],*ref[2];             /* planar per channel */
  size_t out_n,out_at;
  int running,eof,final,done,parked;
  decode_lane lane[];
};

static void decode_task(void *opaque,unsigned c)
{
  struct lsx_dsd_f64_decode_team *t=opaque;
  decode_lane *l=&t->lane[c];
  const size_t offered=t->in_n[!t->stage]-t->in_at;
  double *out=t->out[t->out_w]+c*t->capacity;
  double *ref=t->paired?t->ref[t->out_w]+c*t->capacity:NULL;
  sox_dsd_status_t rc=SOX_DSD_NEED_INPUT;
  size_t used=0,made=0;
  if (offered) {
    sox_dsd_packed_block_t b;
    sox_dsd_packed_block_init(&b);
    b.data=t->in[!t->stage]+c*(TEAM_NATIVE/8);b.bytes=TEAM_NATIVE/8;
    b.frames=t->in_n[!t->stage];b.channels=1;
    b.channel_stride=TEAM_NATIVE/8;b.byte_stride=1;
    b.bit_order=SOX_DSD_PACKED_MSB;b.last_valid_bits=(unsigned)((b.frames-1)%8+1);
    used=offered;made=t->capacity;
    rc=ref?lsx_dsd_decoder_process_packed_ref(l->api,&b,t->in_at,&used,out,ref,&made):
        sox_dsd_decoder_process_packed(l->api,&b,t->in_at,&used,out,&made);
  }
  if (rc==SOX_DSD_NEED_INPUT && used==offered && t->final && made<t->capacity) {
    size_t more=t->capacity-made;
    rc=ref?lsx_dsd_decoder_finish_ref(l->api,out+made,ref+made,&more):
        sox_dsd_decoder_finish(l->api,out+made,&more);
    made+=more;
  }
  l->used=used;l->made=made;l->status=rc;
}

static sox_dsd_status_t team_settle(lsx_dsd_f64_decode *d)
{
  struct lsx_dsd_f64_decode_team *t=d->team;
  const decode_lane *l=t->lane;
  unsigned c;
  if (!t->running) return d->error;
  lsx_dsd_team_wait(t->team,&t->job);
  t->running=0;
  for (c=0;c<t->channels;++c)
    if (l[c].status!=SOX_DSD_NEED_INPUT && l[c].status!=SOX_DSD_NEED_OUTPUT &&
        l[c].status!=SOX_DSD_DONE) return latch(d,l[c].status);
  for (c=1;c<t->channels;++c)
    if (l[c].used!=l->used || l[c].made!=l->made || l[c].status!=l->status)
      return latch(d,SOX_DSD_NUMERIC_ERROR);
  if (!t->parked) {
    uint64_t at=0,last=0;
    for (c=0;c<t->channels && lsx_dsd_decoder_parked(l[c].api,&at);++c)
      if (at>last) last=at;
    if (c==t->channels) {
      t->parked=1;
      lsx_debug("zero-spill reference parked after %" PRIu64 " native frames",last);
    }
  }
  t->in_at+=l->used;
  t->done=l->status==SOX_DSD_DONE;
  t->out_n=l->made;t->out_at=0;t->out_w^=1u;
  return SOX_DSD_OK;
}

/* The caller has drained the previous PCM. */
static sox_dsd_status_t team_advance(lsx_dsd_f64_decode *d)
{
  struct lsx_dsd_f64_decode_team *t=d->team;
  if (team_settle(d)!=SOX_DSD_OK) return d->error;
  if (t->done) return SOX_DSD_OK;
  if (t->in_at==t->in_n[!t->stage] && (t->in_n[t->stage]==TEAM_NATIVE || t->eof)) {
    t->in_n[!t->stage]=t->in_at=0;
    t->stage^=1u;
  }
  t->final=t->eof && !t->in_n[t->stage];
  if (t->in_at<t->in_n[!t->stage] || t->final) {
    t->running=1;
    lsx_dsd_team_submit(t->team,&t->job);
  }
  return SOX_DSD_OK;
}

static size_t team_drain(struct lsx_dsd_f64_decode_team *t,double *pcm,double *ref,size_t capacity)
{
  const size_t n=min(capacity,t->out_n-t->out_at);
  size_t i;unsigned c;
  for (c=0;c<t->channels;++c) {
    const double *from=t->out[!t->out_w]+c*t->capacity+t->out_at;
    for (i=0;i<n;++i) pcm[i*t->channels+c]=from[i];
    if (!ref) continue;
    from=t->ref[!t->out_w]+c*t->capacity+t->out_at;
    for (i=0;i<n;++i) ref[i*t->channels+c]=from[i];
  }
  t->out_at+=n;
  if (t->out_at==t->out_n) t->out_at=t->out_n=0;
  return n;
}

/* Append n decisions of every channel to the staging batch. */
static int team_stage(struct lsx_dsd_f64_decode_team *t,const sox_sample_t *in,
    const sox_dsd_packed_block_t *packed,size_t start,size_t n)
{
  const size_t at=t->in_n[t->stage];
  unsigned c;
  for (c=0;c<t->channels;++c) {
    uint8_t *to=t->in[t->stage]+c*(TEAM_NATIVE/8);
    size_t i=0;
    /* Bytes start zeroed: clear on the first decision of each. */
    while (i<n) {
      const unsigned bit=(unsigned)((at+i)&7u);
      const unsigned take=(unsigned)min(n-i,(size_t)(8-bit));
      unsigned v=0,k;
      if (packed) v=lsx_dsd_packed_slice(packed,start+i,c,take);
      else for (k=0;k<take;++k) {
        const sox_sample_t x=in[(i+k)*t->channels+c];
        if (x!=SOX_SAMPLE_MAX && x!=-SOX_SAMPLE_MAX) return 0;
        v|=(unsigned)(x==SOX_SAMPLE_MAX)<<(7-k);
      }
      if (!bit) to[(at+i)/8]=(uint8_t)v;
      else to[(at+i)/8]|=(uint8_t)(v>>bit);
      i+=take;
    }
  }
  t->in_n[t->stage]+=n;
  return 1;
}

static sox_dsd_status_t team_process(lsx_dsd_f64_decode *d,const sox_sample_t *in,
    const sox_dsd_packed_block_t *packed,size_t start,size_t *nf,double *pcm,double *ref,size_t *pf)
{
  struct lsx_dsd_f64_decode_team *t=d->team;
  const size_t offered=*nf,capacity=*pf;
  size_t used=0,made=0;
  *nf=*pf=0;
  if (!capacity) return SOX_DSD_NEED_OUTPUT;
  if (!pcm || (ref!=NULL)!=(t->paired!=0) || (offered && !in && !packed) ||
      (packed && (!lsx_dsd_packed_validate(packed) || packed->channels!=t->channels ||
        start>packed->frames || offered>packed->frames-start))) return SOX_DSD_BAD_ARGUMENT;
  do {
    if (t->in_n[t->stage]==TEAM_NATIVE && !t->out_n && team_advance(d)!=SOX_DSD_OK) return d->error;
    if (!made) made=team_drain(t,pcm,ref,capacity);
    used=min(offered,TEAM_NATIVE-t->in_n[t->stage]);
    if (used && !team_stage(t,in,packed,start,used)) return SOX_DSD_NUMERIC_ERROR;
  } while (offered && !used && !made);
  *nf=used;*pf=made;
  return used<offered || t->out_n?SOX_DSD_NEED_OUTPUT:SOX_DSD_NEED_INPUT;
}

static sox_dsd_status_t team_finish(lsx_dsd_f64_decode *d,double *pcm,double *ref,size_t *pf)
{
  struct lsx_dsd_f64_decode_team *t=d->team;
  const size_t capacity=*pf;
  *pf=0;
  if (!capacity) return SOX_DSD_NEED_OUTPUT;
  if (!pcm || (ref!=NULL)!=(t->paired!=0)) return SOX_DSD_BAD_ARGUMENT;
  t->eof=1;
  while (!t->out_n) {
    if (t->done && !t->running) return SOX_DSD_DONE;
    if (team_advance(d)!=SOX_DSD_OK) return d->error;
  }
  *pf=team_drain(t,pcm,ref,capacity);
  return !t->out_n && t->done && !t->running?SOX_DSD_DONE:SOX_DSD_NEED_OUTPUT;
}

static void decode_team_destroy(lsx_dsd_f64_decode *d)
{
  struct lsx_dsd_f64_decode_team *t=d->team;
  unsigned i;
  if (!t) return;
  if (t->running) lsx_dsd_team_wait(t->team,&t->job);
  for (i=0;i<t->channels;++i)
    if (t->lane[i].api!=d->api) sox_dsd_decoder_destroy(t->lane[i].api);
  for (i=0;i<2;++i) {lsx_dsd_free(t->in[i]);lsx_dsd_free(t->out[i]);lsx_dsd_free(t->ref[i]);}
  lsx_dsd_free(t);
  d->team=NULL;
}

/* Replace a pristine decoder by one decoder per channel on a worker team
 * that outlives it. Returns 0 and keeps the serial decoder if the team or
 * the memory budget does not allow it; that is never an error. */
int lsx_dsd_f64_decode_threads(lsx_dsd_f64_decode *d,lsx_dsd_team *team)
{
  struct lsx_dsd_f64_decode_team *t;
  const unsigned channels=d && d->api?d->options.channels:0;
  sox_dsd_decode_options_t one;
  uint64_t frames;
  size_t out_bytes;
  unsigned i;
  if (!team || channels<2 || lsx_dsd_team_size(team)<2 || d->team || d->error ||
      d->native_seen || d->pcm_seen || d->finishing) return 0;
  if (!lsx_dsd_count_convert(TEAM_NATIVE,d->options.native_hz,d->options.output_hz,&frames) ||
      frames>SIZE_MAX/channels/sizeof(double)-TEAM_SPARE) return 0;
  frames+=TEAM_SPARE;
  out_bytes=(size_t)frames*channels*sizeof(double);
  /* A single-channel decoder is not larger than the present one. */
  if (d->charge>UINT64_MAX/channels/4 ||
      !lsx_dsd_memory_fits(d->charge*channels+2*(uint64_t)out_bytes*(d->paired?2u:1u)+
          2*(uint64_t)channels*(TEAM_NATIVE/8)+sizeof(*t)+channels*sizeof(*t->lane))) return 0;
  t=lsx_dsd_calloc(1,sizeof(*t)+channels*sizeof(*t->lane));
  if (!t) return 0;
  d->team=t;
  t->team=team;t->job.task=decode_task;t->job.context=t;t->job.tasks=channels;
  t->channels=channels;t->capacity=(size_t)frames;t->paired=d->paired!=0;
  one=d->options;one.channels=1;
  for (i=0;i<channels;++i)
    if ((d->paired?lsx_dsd_decoder_create_paired:sox_dsd_decoder_create)(&one,&t->lane[i].api)!=SOX_DSD_OK) goto serial;
  for (i=0;i<2;++i) {
    t->in[i]=lsx_dsd_malloc((size_t)channels*(TEAM_NATIVE/8));
    t->out[i]=lsx_dsd_malloc(out_bytes);
    t->ref[i]=d->paired?lsx_dsd_malloc(out_bytes):NULL;
    if (!t->in[i] || !t->out[i] || (d->paired && !t->ref[i])) goto serial;
  }
  /* The first channel's decoder stands for the job in reports. */
  for (i=0;i<channels;++i) lsx_dsd_decoder_set_member(t->lane[i].api,channels);
  sox_dsd_decoder_destroy(d->api);
  d->api=t->lane[0].api;
  return 1;
serial:
  decode_team_destroy(d);
  return 0;
}

/* Stop the team's use of the decoders, for reports after an early exit. */
void lsx_dsd_f64_decode_quiesce(lsx_dsd_f64_decode *d)
{
  if (d && d->team && d->team->running) {
    lsx_dsd_team_wait(d->team->team,&d->team->job);d->team->running=0;
    if (!d->error) d->error=SOX_DSD_IO_ERROR; /* the round's results are dropped */
  }
}

sox_dsd_status_t lsx_dsd_f64_decode_init(lsx_dsd_f64_decode *d,
    const sox_dsd_decode_options_t *o,int known,uint64_t frames)
{
  return decode_init(d,o,known,frames,0);
}

/* Zero-spill pairing: the decoder also delivers its numeric-zero
 * reference words (edge-only reference reconstruction). */
sox_dsd_status_t lsx_dsd_f64_decode_init_paired(lsx_dsd_f64_decode *d,
    const sox_dsd_decode_options_t *o,int known,uint64_t frames)
{
  return decode_init(d,o,known,frames,1);
}

static sox_dsd_status_t advance(lsx_dsd_f64_decode *d,
    size_t requested,size_t consumed,size_t produced,sox_dsd_status_t st)
{
  if (st!=SOX_DSD_NEED_INPUT && st!=SOX_DSD_NEED_OUTPUT)
    return latch(d,st);
  if (consumed>requested || (requested && !consumed && !produced) ||
      (uint64_t)consumed>UINT64_MAX-d->native_seen ||
      (uint64_t)produced>UINT64_MAX-d->pcm_seen ||
      (d->length_known &&
       ((uint64_t)consumed>d->native_expected-d->native_seen ||
        (uint64_t)produced>d->pcm_expected-d->pcm_seen)))
    return latch(d,SOX_DSD_NUMERIC_ERROR);
  d->native_seen+=consumed;
  d->pcm_seen+=produced;
  return st;
}

sox_dsd_status_t lsx_dsd_f64_decode_process_ref(lsx_dsd_f64_decode *d,
    const sox_sample_t *in,size_t *nf,double *pcm,double *ref,size_t *pf)
{
  size_t requested,capacity;
  sox_dsd_status_t st;
  if (!d || !nf || !pf) return SOX_DSD_BAD_ARGUMENT;
  if (d->error) return d->error;
  if (d->finishing) return latch(d,SOX_DSD_BAD_ARGUMENT);
  requested=*nf;capacity=*pf;
  if (d->length_known && requested>d->native_expected-d->native_seen)
    return latch(d,SOX_DSD_NUMERIC_ERROR);
  st=d->team?team_process(d,in,NULL,0,nf,pcm,ref,pf):
      ref?lsx_dsd_decoder_process_ref(d->api,in,nf,pcm,ref,pf):
      sox_dsd_decoder_process(d->api,in,nf,pcm,pf);
  if (*pf>capacity) return latch(d,SOX_DSD_NUMERIC_ERROR);
  return advance(d,requested,*nf,*pf,st);
}

sox_dsd_status_t lsx_dsd_f64_decode_process(lsx_dsd_f64_decode *d,
    const sox_sample_t *in,size_t *nf,double *pcm,size_t *pf)
{
  return lsx_dsd_f64_decode_process_ref(d,in,nf,pcm,NULL,pf);
}

sox_dsd_status_t lsx_dsd_f64_decode_process_packed_ref(lsx_dsd_f64_decode *d,
    const sox_dsd_packed_block_t *in,size_t start,
    size_t *nf,double *pcm,double *ref,size_t *pf)
{
  size_t requested,capacity;
  sox_dsd_status_t st;
  if (!d || !nf || !pf) return SOX_DSD_BAD_ARGUMENT;
  if (d->error) return d->error;
  if (d->finishing) return latch(d,SOX_DSD_BAD_ARGUMENT);
  requested=*nf;capacity=*pf;
  if (d->length_known && requested>d->native_expected-d->native_seen)
    return latch(d,SOX_DSD_NUMERIC_ERROR);
  st=d->team?team_process(d,NULL,in,start,nf,pcm,ref,pf):
      ref?lsx_dsd_decoder_process_packed_ref(d->api,in,start,nf,pcm,ref,pf):
      sox_dsd_decoder_process_packed(d->api,in,start,nf,pcm,pf);
  if (*pf>capacity) return latch(d,SOX_DSD_NUMERIC_ERROR);
  return advance(d,requested,*nf,*pf,st);
}

sox_dsd_status_t lsx_dsd_f64_decode_process_packed(lsx_dsd_f64_decode *d,
    const sox_dsd_packed_block_t *in,size_t start,
    size_t *nf,double *pcm,size_t *pf)
{
  return lsx_dsd_f64_decode_process_packed_ref(d,in,start,nf,pcm,NULL,pf);
}

sox_dsd_status_t lsx_dsd_f64_decode_finish_ref(lsx_dsd_f64_decode *d,
    double *pcm,double *ref,size_t *pf)
{
  size_t capacity;
  sox_dsd_status_t st;
  if (!d || !pf) return SOX_DSD_BAD_ARGUMENT;
  if (d->error) return d->error;
  if (d->finished) {*pf=0;return SOX_DSD_DONE;}
  if (d->length_known && d->native_seen!=d->native_expected)
    return latch(d,SOX_DSD_IO_ERROR);
  capacity=*pf;
  d->finishing=1;
  st=d->team?team_finish(d,pcm,ref,pf):
      ref?lsx_dsd_decoder_finish_ref(d->api,pcm,ref,pf):
      sox_dsd_decoder_finish(d->api,pcm,pf);
  if ((st!=SOX_DSD_DONE && st!=SOX_DSD_NEED_OUTPUT) ||
      *pf>capacity || (uint64_t)*pf>UINT64_MAX-d->pcm_seen ||
      (d->length_known && (uint64_t)*pf>d->pcm_expected-d->pcm_seen))
    return latch(d,st==SOX_DSD_NEED_OUTPUT || st==SOX_DSD_DONE?
        SOX_DSD_NUMERIC_ERROR:st);
  d->pcm_seen+=*pf;
  if (st==SOX_DSD_DONE) {
    if (d->length_known && d->pcm_seen!=d->pcm_expected)
      return latch(d,SOX_DSD_NUMERIC_ERROR);
    d->finished=1;
  } else if (!*pf) return latch(d,SOX_DSD_NUMERIC_ERROR);
  return st;
}

sox_dsd_status_t lsx_dsd_f64_decode_finish(lsx_dsd_f64_decode *d,
    double *pcm,size_t *pf)
{
  return lsx_dsd_f64_decode_finish_ref(d,pcm,NULL,pf);
}

void lsx_dsd_f64_decode_destroy(lsx_dsd_f64_decode *d)
{
  if (!d) return;
  decode_team_destroy(d);
  sox_dsd_decoder_destroy(d->api);
  memset(d,0,sizeof(*d));
}
