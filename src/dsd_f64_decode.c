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
#include "dsd_edge.h"
#include "dsd_words.h"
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

/* Batched decoder. The coordinator collects the native decisions of a round
 * for every channel; one single-channel decoder per channel, as the ordinary
 * effect graph runs them, turns a round into PCM. Every channel sees the
 * same input counts, so all run in lock step and give the words of the
 * multichannel decoder.
 *
 * On a worker team the filters before the resampler, which hold most of the
 * work and have a finite memory, are run apart from the decoders: a round is
 * cut into segments, and each is filtered from the decisions in it and those
 * just before (the front job). The decoders then take these outputs in order
 * (the back job). Three rounds are under way at a time: one is filled, one
 * in its front job, one in its back job or being read. Whichever task ends a
 * job starts the next one that was waiting for it. */
#define SERIAL_NATIVE 262144u         /* native decisions per channel and round */
#define SEGMENT 65536u                /* least decisions of a front task */
#define SPARE 4096u                   /* PCM frames for late SRC blocks */
#define ROUNDS 3u
typedef struct {
  lsx_dsd_edge_help help;             /* first member */
  lsx_dsd_team *team;
  lsx_dsd_team_job job;
} edge_team;
typedef struct {
  sox_dsd_decoder_t *api;
  edge_team edge;
  struct {
    size_t used,made;
    sox_dsd_status_t status;
  } result[ROUNDS];                   /* of the latest back job, by round */
  char apart[64];
} decode_lane;
typedef struct {
  struct lsx_dsd_f64_decode_team *owner;
  uint8_t *in;                        /* planar, LSB first; pad bytes before each channel */
  double *mid,*out,*ref;              /* planar per channel */
  size_t n,at;                        /* decisions; those taken by the decoders */
  size_t ahead;                       /* decisions that the front job covers */
  size_t begin;                       /* the first of them: no history before it */
  unsigned number;                    /* of the round, from 0 */
  int final;                          /* nothing follows this round */
  int whole,settled;                  /* it is decoded; its results are taken */
  lsx_dsd_team_job front,back;
  unsigned fronts,backs;              /* tasks done; atomic */
} decode_round;
struct lsx_dsd_f64_decode_team {
  lsx_dsd_team *team;                 /* NULL: serial, one round */
  unsigned channels,paired,rounds;
  unsigned fill,drain;                /* round numbers, counted from 0 */
  size_t native,capacity;             /* decisions and PCM frames per round */
  size_t pad,stride;                  /* bytes before, and per channel */
  size_t factor,segment,unit;
  size_t out_n,out_at;
  int open,eof,done,parked;           /* open: the fill round takes input */
  unsigned waits[ROUNDS+1];           /* by number: what the back job waits for; atomic */
  unsigned scratches,*taken;          /* front scratch, one per thread */
  double *scratch;void *scratch_raw;
  size_t scratch_words;
  decode_round round[ROUNDS];
  decode_lane lane[];
};

static void edge_begin(lsx_dsd_edge_help *help,void (*task)(void *,unsigned),void *context,
    unsigned tasks)
{
  edge_team *e=(edge_team *)(void *)help;
  e->job.task=task;e->job.context=context;e->job.tasks=tasks;
  lsx_dsd_team_submit_first(e->team,&e->job);
}
static void edge_end(lsx_dsd_edge_help *help)
{
  edge_team *e=(edge_team *)(void *)help;
  lsx_dsd_team_join(e->team,&e->job);
}

static void start_back(decode_round *r)
{
  __atomic_store_n(&r->backs,0,__ATOMIC_RELAXED);
  lsx_dsd_team_submit_first(r->owner->team,&r->back);
}
/* A back job waits for its front job and for the previous round's back job. */
static void release_back(struct lsx_dsd_f64_decode_team *t,unsigned number)
{
  if (!__atomic_sub_fetch(&t->waits[number%(ROUNDS+1)],1,__ATOMIC_ACQ_REL))
    start_back(&t->round[number%ROUNDS]);
}

static void front_task(void *opaque,unsigned index)
{
  decode_round *r=opaque;
  struct lsx_dsd_f64_decode_team *t=r->owner;
  const unsigned c=index%t->channels;
  const size_t from=index/t->channels*t->segment;
  if (from>=r->begin && from<r->ahead) {
    const size_t n=min(t->segment,r->ahead-from);
    unsigned s=0;
    while (__atomic_exchange_n(&t->taken[s],1,__ATOMIC_ACQUIRE)) s=(s+1)%t->scratches;
    lsx_dsd_reconstruction_ahead_run(lsx_dsd_decoder_front(t->lane[0].api),
        r->in+c*t->stride+t->pad+from/8,n,r->mid+(c*t->native+from)/t->factor,
        t->scratch+s*t->scratch_words);
    __atomic_store_n(&t->taken[s],0,__ATOMIC_RELEASE);
  }
  if (__atomic_add_fetch(&r->fronts,1,__ATOMIC_ACQ_REL)==r->front.tasks) release_back(t,r->number);
}

static void back_task(void *opaque,unsigned c)
{
  decode_round *r=opaque;
  struct lsx_dsd_f64_decode_team *t=r->owner;
  decode_lane *l=&t->lane[c];
  const size_t offered=r->n-r->at;
  double *out=r->out+c*t->capacity;
  double *ref=t->paired?r->ref+c*t->capacity:NULL;
  sox_dsd_status_t rc=SOX_DSD_NEED_INPUT;
  size_t used=0,made=0;
  if (offered) {
    sox_dsd_packed_block_t b;
    sox_dsd_packed_block_init(&b);
    b.data=r->in+c*t->stride+t->pad;b.bytes=t->native/8;
    b.frames=r->n;b.channels=1;
    b.channel_stride=t->native/8;b.byte_stride=1;
    b.bit_order=SOX_DSD_PACKED_LSB;b.last_valid_bits=(unsigned)((b.frames-1)%8+1);
    used=offered;made=t->capacity;
    if (r->ahead) lsx_dsd_decoder_ahead(l->api,r->mid+c*t->native/t->factor,
        r->begin,r->ahead);
    rc=ref?lsx_dsd_decoder_process_packed_ref(l->api,&b,r->at,&used,out,ref,&made):
        sox_dsd_decoder_process_packed(l->api,&b,r->at,&used,out,&made);
    lsx_dsd_decoder_ahead(l->api,NULL,0,0);
  }
  if (rc==SOX_DSD_NEED_INPUT && used==offered && r->final && made<t->capacity) {
    size_t more=t->capacity-made;
    rc=ref?lsx_dsd_decoder_finish_ref(l->api,out+made,ref+made,&more):
        sox_dsd_decoder_finish(l->api,out+made,&more);
    made+=more;
  }
  l->result[r-t->round].used=used;l->result[r-t->round].made=made;
  l->result[r-t->round].status=rc;
  if (!t->team) {
    if (!c) r->whole=r->final?rc==SOX_DSD_DONE:used==offered && rc==SOX_DSD_NEED_INPUT;
    return;
  }
  /* All lanes end alike, or the coordinator finds the error. A round that
   * needs another call for its output is resumed by the coordinator. */
  if (__atomic_add_fetch(&r->backs,1,__ATOMIC_ACQ_REL)==t->channels) {
    r->whole=r->final?rc==SOX_DSD_DONE:used==offered && rc==SOX_DSD_NEED_INPUT;
    if (r->whole && !r->final) release_back(t,r->number+1);
  }
}

/* The fill round is full, or the stream ends: hand it on. */
static void submit_round(struct lsx_dsd_f64_decode_team *t)
{
  decode_round *r=&t->round[t->fill%t->rounds];
  size_t cover=0;
  r->at=0;r->final=t->eof;r->whole=r->settled=0;
  if (t->team && t->unit) cover=r->n-r->n%t->unit;
  r->begin=r->number?0:t->segment;
  r->ahead=cover>r->begin?cover:0;
  ++t->fill;t->open=0;
  if (!t->team) return;
  __atomic_store_n(&t->waits[(r->number+1)%(ROUNDS+1)],2,__ATOMIC_RELAXED);
  r->back.finished=0;r->back.tasks=t->channels;
  r->fronts=0;
  r->front.tasks=r->ahead?(unsigned)((r->ahead+t->segment-1)/t->segment)*t->channels:0;
  if (r->ahead) lsx_dsd_team_submit(t->team,&r->front);
  else release_back(t,r->number);
}

/* Prepare the next fill round; the caller has made sure that it is free. */
static void open_round(struct lsx_dsd_f64_decode_team *t)
{
  decode_round *r=&t->round[t->fill%t->rounds];
  const decode_round *last=&t->round[(t->fill+t->rounds-1)%t->rounds];
  unsigned c;
  if (t->fill && t->pad) for (c=0;c<t->channels;++c)
    memcpy(r->in+c*t->stride,last->in+c*t->stride+t->native/8,t->pad);
  r->n=0;r->number=t->fill;t->open=1;
}

/* Wait for the back job of the drain round and take its results. */
static sox_dsd_status_t team_settle(lsx_dsd_f64_decode *d)
{
  struct lsx_dsd_f64_decode_team *t=d->team;
  const unsigned k=t->drain%t->rounds;
  decode_round *r=&t->round[k];
  const decode_lane *l=t->lane;
  unsigned c;
  if (t->team) {
    if (r->ahead) lsx_dsd_team_wait(t->team,&r->front);
    lsx_dsd_team_wait(t->team,&r->back);
  } else for (c=0;c<t->channels;++c) back_task(r,c);
  r->settled=1;
  for (c=0;c<t->channels;++c)
    if (l[c].result[k].status!=SOX_DSD_NEED_INPUT && l[c].result[k].status!=SOX_DSD_NEED_OUTPUT &&
        l[c].result[k].status!=SOX_DSD_DONE) return latch(d,l[c].result[k].status);
  for (c=1;c<t->channels;++c)
    if (l[c].result[k].used!=l->result[k].used || l[c].result[k].made!=l->result[k].made ||
        l[c].result[k].status!=l->result[k].status) return latch(d,SOX_DSD_NUMERIC_ERROR);
  if (!r->whole && !l->result[k].used && !l->result[k].made) return latch(d,SOX_DSD_NUMERIC_ERROR);
  r->at+=l->result[k].used;
  t->out_n=l->result[k].made;t->out_at=0;
  return SOX_DSD_OK;
}

/* The drain round's PCM is taken: on to its rest or to the next round. */
static void team_next(struct lsx_dsd_f64_decode_team *t)
{
  decode_round *r=&t->round[t->drain%t->rounds];
  if (r->whole) {
    if (r->final) {
      uint64_t at=0,last=0;
      unsigned c;
      t->done=1;
      for (c=0;c<t->channels && lsx_dsd_decoder_parked(t->lane[c].api,&at);++c)
        if (at>last) last=at;
      if (c==t->channels)
        lsx_debug("zero-spill reference parked after %" PRIu64 " native frames",last);
    }
    ++t->drain;
  } else {
    r->settled=0;
    if (t->team) start_back(r);
  }
}

/* Make PCM available or a round free, the caller having taken all PCM. */
static sox_dsd_status_t team_advance(lsx_dsd_f64_decode *d)
{
  if (team_settle(d)!=SOX_DSD_OK) return d->error;
  if (!d->team->out_n) team_next(d->team);
  return SOX_DSD_OK;
}

static size_t team_drain(struct lsx_dsd_f64_decode_team *t,double *pcm,double *ref,size_t capacity)
{
  const decode_round *r=&t->round[t->drain%t->rounds];
  const size_t n=min(capacity,t->out_n-t->out_at),channels=t->channels;
  size_t i;unsigned c;
  if (!n) return 0;
  for (c=0;c<channels;++c) {
    const double *from=r->out+c*t->capacity+t->out_at;
    for (i=0;i<n;++i) pcm[i*channels+c]=from[i];
    if (!ref) continue;
    from=r->ref+c*t->capacity+t->out_at;
    for (i=0;i<n;++i) ref[i*channels+c]=from[i];
  }
  t->out_at+=n;
  if (t->out_at==t->out_n) {t->out_at=t->out_n=0;team_next(t);}
  return n;
}

/* Append n decisions of every channel to the fill round. */
static int team_stage(struct lsx_dsd_f64_decode_team *t,const sox_sample_t *in,
    const sox_dsd_packed_block_t *packed,size_t start,size_t n)
{
  decode_round *r=&t->round[t->fill%t->rounds];
  const size_t at=r->n;
  size_t whole=0;
  unsigned c;
#ifdef LSX_DSD_WORDS_SSE2
  if (!packed && t->channels<=2 && !(at&7u)) {
    uint8_t *a=r->in+t->pad+at/8,*b=a+t->stride;
    __m128i bad=_mm_setzero_si128();
    size_t k;
    whole=n/8;
    if (t->channels==1) for (k=0;k<whole;++k) a[k]=(uint8_t)lsx_dsd_words_mono_bits(in+8*k,&bad);
    else for (k=0;k<whole;++k) lsx_dsd_words_stereo_bits(in+16*k,a+k,b+k,&bad);
    if (lsx_dsd_words_any(bad)) return 0;
    whole*=8;
  }
#endif
  for (c=0;c<t->channels;++c) {
    uint8_t *to=r->in+c*t->stride+t->pad+at/8;
    size_t i=whole;
    if (packed && !(at&7u) && !((packed->bit_offset+start)&7u)) { /* whole bytes */
      const size_t bytes=n/8;
      const uint8_t *from=packed->data+c*packed->channel_stride+
          (packed->bit_offset+start)/8*packed->byte_stride;
      const int msb=packed->bit_order==SOX_DSD_PACKED_MSB;
      size_t k=0;
      if (packed->byte_stride==1) {
        if (!msb) {memcpy(to,from,bytes);k=bytes;}
        else for (;k+8<=bytes;k+=8) {
          uint64_t v;
          memcpy(&v,from+k,8);v=lsx_dsd_reverse_bytes(v);memcpy(to+k,&v,8);
        }
      }
      for (;k<bytes;++k) {
        const uint8_t v=from[k*packed->byte_stride];
        to[k]=msb?lsx_dsd_reverse_byte(v):v;
      }
      i=8*bytes;
    }
    to-=at/8;
    /* Bytes start zeroed: clear on the first decision of each. */
    while (i<n) {
      const unsigned bit=(unsigned)((at+i)&7u);
      const unsigned take=(unsigned)min(n-i,(size_t)(8-bit));
      unsigned v=0,k;
      if (packed) v=lsx_dsd_reverse_byte(lsx_dsd_packed_slice(packed,start+i,c,take));
      else for (k=0;k<take;++k) {
        const sox_sample_t x=in[(i+k)*t->channels+c];
        if (x!=SOX_SAMPLE_MAX && x!=-SOX_SAMPLE_MAX) return 0;
        v|=(unsigned)(x==SOX_SAMPLE_MAX)<<k;
      }
      if (!bit) to[(at+i)/8]=(uint8_t)v;
      else to[(at+i)/8]|=(uint8_t)(v<<bit);
      i+=take;
    }
  }
  r->n+=n;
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
    if (t->open && t->round[t->fill%t->rounds].n==t->native) submit_round(t);
    if (!t->open) {
      if (t->fill-t->drain<t->rounds) open_round(t);
      else if (!t->out_n && team_advance(d)!=SOX_DSD_OK) return d->error;
    }
    if (!made) made=team_drain(t,pcm,ref,capacity);
    used=t->open?min(offered,t->native-t->round[t->fill%t->rounds].n):0;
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
  while (!t->out_n) {
    if (t->done) return SOX_DSD_DONE;
    if (!t->eof) {
      if (!t->open && t->fill-t->drain<t->rounds) open_round(t);
      if (t->open) {t->eof=1;submit_round(t);}
    }
    if (team_advance(d)!=SOX_DSD_OK) return d->error;
  }
  *pf=team_drain(t,pcm,ref,capacity);
  return t->done?SOX_DSD_DONE:SOX_DSD_NEED_OUTPUT;
}

/* Wait for every task that runs or will run by itself. */
static int team_stop(struct lsx_dsd_f64_decode_team *t)
{
  unsigned k;
  int runs=1;
  if (!t->team || t->drain==t->fill) return 0;
  for (k=t->drain;k!=t->fill;++k) {
    decode_round *r=&t->round[k%t->rounds];
    if (r->ahead) lsx_dsd_team_wait(t->team,&r->front);
    if (runs && !r->settled) lsx_dsd_team_wait(t->team,&r->back);
    runs=runs && r->whole;
  }
  return 1;
}

static void decode_team_destroy(lsx_dsd_f64_decode *d)
{
  struct lsx_dsd_f64_decode_team *t=d->team;
  unsigned i;
  if (!t) return;
  team_stop(t);
  for (i=0;i<t->channels;++i)
    if (d->borrowed) {
      if (!t->lane[i].api) continue;
      lsx_dsd_reconstruction_help(lsx_dsd_decoder_front(t->lane[i].api),NULL);
      lsx_dsd_decoder_set_member(t->lane[i].api,0);
    } else if (t->lane[i].api!=d->api) sox_dsd_decoder_destroy(t->lane[i].api);
  for (i=0;i<ROUNDS;++i) {
    lsx_dsd_free(t->round[i].in);lsx_dsd_free(t->round[i].mid);
    lsx_dsd_free(t->round[i].out);lsx_dsd_free(t->round[i].ref);
  }
  lsx_dsd_free(t->taken);lsx_dsd_free(t->scratch_raw);
  lsx_dsd_free(t);
  d->team=NULL;
}

/* Replace a pristine decoder by one decoder per channel on a worker team
 * that outlives it, or on none. Returns 0 for a decoder that works without
 * a team: that is never an error, and the words are the same. */
static int decode_threads(lsx_dsd_f64_decode *d,sox_dsd_decoder_t *const *lanes,lsx_dsd_team *team)
{
  struct lsx_dsd_f64_decode_team *t;
  const unsigned channels=d && d->api?d->options.channels:0;
  const unsigned threads=lsx_dsd_team_size(team);
  sox_dsd_decode_options_t one;
  uint64_t frames,need;
  size_t native=SERIAL_NATIVE,factor=1,unit=0,before=0,scratch=0,segment=SEGMENT,mid,stride;
  unsigned i,parts=1;
  if (!channels || d->team || d->error || d->native_seen || d->pcm_seen || d->finishing) return 0;
  if (threads<2) team=NULL;
  if (team && lsx_dsd_reconstruction_ahead_shape(lsx_dsd_decoder_front(d->api),
        &factor,&unit,&before,&scratch)) {
    /* The decisions before a segment are filtered twice: keep them few. */
    segment=max((size_t)SEGMENT,16*before);
    segment=(segment+unit-1)/unit*unit;
    parts=(2*threads+channels-1)/channels;
    if (parts<4) parts=4;
  } else unit=0;
  for (;;parts/=2) {
    if (unit) native=segment*parts;
    if (!lsx_dsd_count_convert(native,d->options.native_hz,d->options.output_hz,&frames) ||
        frames>SIZE_MAX/channels/sizeof(double)/4-SPARE) return 0;
    frames+=SPARE;
    mid=unit?native/factor*channels:0;
    stride=before/8+8+native/8;
    /* A single-channel decoder is not larger than the present one. */
    if (d->charge>UINT64_MAX/channels/4) return 0;
    need=d->charge*channels+sizeof(*t)+channels*sizeof(*t->lane)+
        (team?ROUNDS:1)*((uint64_t)stride*channels+mid*sizeof(double)+
            frames*channels*sizeof(double)*(d->paired?2u:1u))+
        (unit?(uint64_t)threads*(scratch*sizeof(double)+sizeof(*t->taken))+64:0);
    if (lsx_dsd_memory_fits(need)) break;
    if (parts<=2) {
      if (!unit) return 0;
      unit=before=0;native=SERIAL_NATIVE;parts=2;
    }
  }
  t=lsx_dsd_calloc(1,sizeof(*t)+channels*sizeof(*t->lane));
  if (!t) return 0;
  d->team=t;
  t->team=team;t->rounds=team?ROUNDS:1;
  t->channels=channels;t->capacity=(size_t)frames;t->paired=d->paired!=0;
  t->native=native;t->pad=stride-native/8;t->stride=stride;
  t->factor=factor;t->segment=segment;t->unit=unit;
  one=d->options;one.channels=1;
  for (i=0;i<channels;++i)
    if (lanes) t->lane[i].api=lanes[i];
    else if ((d->paired?lsx_dsd_decoder_create_paired:sox_dsd_decoder_create)(&one,&t->lane[i].api)!=SOX_DSD_OK) goto serial;
  for (i=0;i<t->rounds;++i) {
    decode_round *r=&t->round[i];
    r->owner=t;
    r->front.task=front_task;r->back.task=back_task;
    r->front.context=r->back.context=r;
    r->in=lsx_dsd_malloc(stride*channels);
    r->mid=mid?lsx_dsd_malloc(mid*sizeof(double)):NULL;
    r->out=lsx_dsd_malloc((size_t)frames*channels*sizeof(double));
    r->ref=d->paired?lsx_dsd_malloc((size_t)frames*channels*sizeof(double)):NULL;
    if (!r->in || (mid && !r->mid) || !r->out || (d->paired && !r->ref)) goto serial;
  }
  if (unit) {
    t->scratches=threads;t->scratch_words=(scratch+7)&~(size_t)7;
    t->taken=lsx_dsd_calloc(threads,sizeof(*t->taken));
    t->scratch_raw=lsx_dsd_malloc(threads*t->scratch_words*sizeof(double)+64);
    if (!t->taken || !t->scratch_raw) goto serial;
    t->scratch=(double *)(((uintptr_t)t->scratch_raw+63)&~(uintptr_t)63);
  }
  t->waits[0]=1;
  if (team) for (i=0;i<channels;++i) {
    edge_team *e=&t->lane[i].edge;
    e->team=team;e->help.threads=threads;
    e->help.begin=edge_begin;e->help.end=edge_end;
    lsx_dsd_reconstruction_help(lsx_dsd_decoder_front(t->lane[i].api),&e->help);
  }
  /* The first channel's decoder stands for the job in reports. */
  for (i=0;i<channels;++i) lsx_dsd_decoder_set_member(t->lane[i].api,channels);
  if (!lanes) sox_dsd_decoder_destroy(d->api);
  d->api=t->lane[0].api;
  return team!=NULL;
serial:
  decode_team_destroy(d);
  return 0;
}
int lsx_dsd_f64_decode_threads(lsx_dsd_f64_decode *d,lsx_dsd_team *team)
{
  return decode_threads(d,NULL,team);
}
int lsx_dsd_f64_decode_lanes(lsx_dsd_f64_decode *d,const sox_dsd_decode_options_t *o,
    int paired,sox_dsd_decoder_t *const *lanes,lsx_dsd_team *team)
{
  memset(d,0,sizeof(*d));
  d->options=*o;d->paired=paired;d->borrowed=1;d->api=lanes[0];
  decode_threads(d,lanes,team);
  if (d->team) return 1;
  memset(d,0,sizeof(*d));
  return 0;
}

sox_dsd_status_t lsx_dsd_f64_decode_flush_ref(lsx_dsd_f64_decode *d,
    double *pcm,double *ref,size_t *pf)
{
  struct lsx_dsd_f64_decode_team *t;
  size_t made=0;
  if (!d || !pf) return SOX_DSD_BAD_ARGUMENT;
  t=d->team;
  if (d->error) return d->error;
  if (!*pf || d->finishing) return SOX_DSD_BAD_ARGUMENT;
  if (!t) {
    size_t none=0;
    const sox_dsd_status_t st=ref?lsx_dsd_f64_decode_process_ref(d,NULL,&none,pcm,ref,pf):
        lsx_dsd_f64_decode_process(d,NULL,&none,pcm,pf);
    return st==SOX_DSD_NEED_INPUT || st==SOX_DSD_NEED_OUTPUT?SOX_DSD_OK:st;
  }
  while (!t->out_n) {
    if (t->open && t->round[t->fill%t->rounds].n) submit_round(t);
    if (t->drain==t->fill) break;
    if (team_advance(d)!=SOX_DSD_OK) return d->error;
  }
  if (t->out_n) made=team_drain(t,pcm,ref,*pf);
  d->pcm_seen+=made;*pf=made;
  return SOX_DSD_OK;
}

uint64_t lsx_dsd_f64_decode_report_at(lsx_dsd_f64_decode *d,uint64_t pcm)
{
  uint64_t native=0;
  if (d && d->api && lsx_dsd_count_convert(pcm,d->options.output_hz,d->options.native_hz,&native))
    lsx_dsd_decoder_report_at(d->api,native,pcm);
  return native;
}

/* Stop the team's use of the decoders, for reports after an early exit. */
void lsx_dsd_f64_decode_quiesce(lsx_dsd_f64_decode *d)
{
  /* the rounds' results are dropped */
  if (d && d->team && team_stop(d->team) && !d->error) d->error=SOX_DSD_IO_ERROR;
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
  if (!d->borrowed) sox_dsd_decoder_destroy(d->api);
  memset(d,0,sizeof(*d));
}
