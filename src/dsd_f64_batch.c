/* Batch engine of the native binary64 encoder; see dsd_f64_batch.h.
 *
 * One round moves every channel through three stages:
 *   LOW    source SRC, prefilter and the interpolator without its last stage;
 *   SHAPE  that last stage (independent FFT blocks), gain and clipping;
 *   BACK   the modulator, two channels in one task where the kernel can.
 * In the caller's thread the stages of a round follow each other on one
 * small set of buffers. With a team, one round runs the three stages of
 * three successive batches at the same time, with two buffers per
 * connection, and SHAPE is divided into several tasks per channel. Every
 * task is the same serial code on the same stream position, so neither the
 * batch size nor the number of threads can reach a decision. */
#ifdef HAVE_CONFIG_H
#include "soxconfig.h"
#endif
#include "sox_i.h"
#include "dsd_f64_batch.h"
#include "pcmdsd.h"
#include "dsd_packed.h"
#include "dsd_team.h"
#include <string.h>

#define SERIAL_BLOCKS 8u      /* SHAPE blocks per channel and round */
#define TEAM_BLOCKS 96u
#define GROUP 8u              /* smallest SHAPE task, in blocks */
#define MAX_PARTS (TEAM_BLOCKS/GROUP)
enum { LOW, SHAPE, BACK };

typedef struct {
  size_t used,blocks,out;
  uint64_t clipped[MAX_PARTS];
  uint64_t before[2];         /* clipped words before each mid buffer */
  double most[2][MAX_PARTS];  /* largest magnitude per SHAPE task, by mid buffer */
  sox_dsd_status_t low,back;
  char apart[64];             /* lanes finish in different threads */
} lane;
typedef struct {unsigned char kind,channel,part;} task;

struct lsx_dsd_f64_batch {
  lsx_pcmdsd *channel[64];
  unsigned channels,parts,blocks;
  lsx_rate_f64_blocks shape;
  lsx_dsd_team *team;
  lsx_dsd_team_job job;
  size_t batch,low_words,mid_words,stride;
  double *in[2],*low[2],*mid[2],*scratch;
  uint8_t *out[2];
  size_t in_n[2],in_at,low_n[2],mid_n[2],out_n,out_at;
  int low_last[2],mid_last[2];
  unsigned in_w,low_w,mid_w,out_w; /* buffers being filled */
  int eof,final,low_done,back_done,running,ran_low,ran_shape,ran_back,paired;
  int flush,dry,broken;            /* dry: LOW has no more blocks without input; broken: LOW failed */
  size_t cut;                      /* words of the BACK buffer that the modulators may take */
  sox_dsd_status_t stop,error;     /* stop: the failure that follows the waiting decisions */
  uint32_t source_hz,native_hz;
  uint64_t failed_at,modulated;    /* source frames; native words so far */
  unsigned tasks;
  task *list;
  lane state[];
};

/* The largest magnitude in one channel of a mid buffer. */
static double known(const lsx_dsd_f64_batch *b,unsigned c,unsigned mid)
{
  double most=0.;
  unsigned k;
  for (k=0;k<b->parts;++k) most=max(most,b->state[c].most[mid][k]);
  return most;
}

static void run(void *opaque,unsigned index)
{
  lsx_dsd_f64_batch *b=opaque;
  const task t=b->list[index];
  const unsigned c=t.channel,two=b->team!=NULL;
  lane *l=&b->state[c];
  lsx_pcmdsd *p=b->channel[c];
  if (t.kind==LOW) {
    const unsigned from=two?!b->in_w:0;
    size_t used=b->in_n[from]-b->in_at;
    l->low=lsx_pcmdsd_low(p,b->in[from]+c*b->batch+b->in_at,&used,b->final,b->blocks,
        b->low[b->low_w]+c*b->low_words,&l->blocks);
    l->used=used;
  } else if (t.kind==SHAPE) {
    const unsigned from=two?!b->low_w:0;
    /* whole groups per part; mid_n counts words, the last block may be cut */
    const size_t total=(b->mid_n[b->mid_w]+b->shape.kept-1)/b->shape.kept,groups=(total+GROUP-1)/GROUP;
    const size_t first=min(total,groups*t.part/b->parts*GROUP),end=min(total,groups*(t.part+1u)/b->parts*GROUP);
    double *scratch=b->scratch+(c*b->parts+t.part)*b->shape.scratch;
    l->most[b->mid_w][t.part]=0.;
    l->clipped[t.part]=first<end?lsx_pcmdsd_shape(p,b->low[from]+c*b->low_words+first*b->shape.hop,
        end-first,min(b->mid_n[b->mid_w],end*b->shape.kept)-first*b->shape.kept,
        b->mid[b->mid_w]+c*b->mid_words+first*b->shape.kept,scratch,&l->most[b->mid_w][t.part]):0;
  } else {
    const unsigned from=two?!b->mid_w:0;
    const double *in=b->mid[from]+c*b->mid_words;
    const size_t n=b->cut;
    const int last=b->mid_last[from] && n==b->mid_n[from] && !b->broken;
    uint8_t *out=b->out[b->out_w]+c*b->stride;
    lsx_pcmdsd_back_known(p,known(b,c,from));
    if (b->paired && c+1<b->channels) {
      size_t made[2];
      sox_dsd_status_t status[2];
      memset(out,0,2*b->stride);
      lsx_pcmdsd_back_known(b->channel[c+1],known(b,c+1,from));
      lsx_pcmdsd_back_pair(p,b->channel[c+1],in,in+b->mid_words,n,last,out,b->stride,made,status);
      l->back=status[0];l[1].back=status[1];l->out=made[0];l[1].out=made[1];
    } else {
      if (!two && b->channels>1) lsx_pcmdsd_serial_handoff(p,b->channel[c?c-1:b->channels-1]);
      memset(out,0,b->stride);
      l->back=lsx_pcmdsd_back(p,in,n,last,out,&l->out);
    }
  }
}

static sox_dsd_status_t fail(lsx_dsd_f64_batch *b,sox_dsd_status_t why)
{
  if (!b->error) b->error=why;
  return b->error;
}

/* The stream fails at native word b->modulated, which is word cut of the BACK
 * buffer. The report of every channel holds what comes before it. */
static void failed(lsx_dsd_f64_batch *b,sox_dsd_status_t why)
{
  const unsigned from=b->team?!b->mid_w:0;
  const uint64_t at=b->modulated;
  unsigned c;
  b->stop=why;
  b->failed_at=at/b->native_hz*b->source_hz+at%b->native_hz*b->source_hz/b->native_hz;
  for (c=0;c<b->channels;++c) lsx_pcmdsd_rewind(b->channel[c],b->failed_at,
      b->state[c].before[from]+lsx_pcmdsd_clips(b->channel[c],b->mid[from]+c*b->mid_words,b->cut));
}

/* The results of the finished tasks. The modulator holds the earlier part of
 * the stream, so its failure is reported before one of the front end. */
static sox_dsd_status_t settle(lsx_dsd_f64_batch *b)
{
  const lane *l=b->state;
  const unsigned two=b->team!=NULL;
  unsigned c,k;
  if (b->ran_back) {
    b->ran_back=0;
    for (c=0;c<b->channels;++c) if (l[c].back!=SOX_DSD_OK) {
      failed(b,l[c].back);
      return fail(b,l[c].back);
    }
    for (c=1;c<b->channels;++c) if (l[c].out!=l->out) return fail(b,SOX_DSD_NUMERIC_ERROR);
    b->out_n=l->out;b->out_at=0;
    b->modulated+=b->cut;
    if (b->cut<b->mid_n[two?!b->mid_w:0]) {
      for (c=0;c<b->channels;++c) {
        const double *x=b->mid[two?!b->mid_w:0]+c*b->mid_words+b->cut;
        if (!lsx_pcmdsd_admissible(b->channel[c],x,1)) {lsx_pcmdsd_refuse(b->channel[c],*x);break;}
      }
      failed(b,SOX_DSD_NUMERIC_ERROR);
    } else if (b->broken && b->mid_last[two?!b->mid_w:0]) {
      for (c=0;c<b->channels;++c) if (lsx_pcmdsd_front_settle(b->channel[c])!=SOX_DSD_OK) break;
      failed(b,SOX_DSD_NUMERIC_ERROR);
    }
    b->back_done=b->mid_last[two?!b->mid_w:0];
    b->mid_n[two?!b->mid_w:0]=0;b->mid_last[two?!b->mid_w:0]=0;
    if (two) b->out_w^=1u;
    if (b->stop) return SOX_DSD_OK;
  }
  if (b->ran_shape) {
    b->ran_shape=0;
    for (c=0;c<b->channels;++c) for (k=0;k<b->parts;++k) lsx_pcmdsd_shaped(b->channel[c],l[c].clipped[k]);
    b->low_n[two?!b->low_w:0]=0;b->low_last[two?!b->low_w:0]=0;
    if (two) b->mid_w^=1u;
  }
  if (b->ran_low) {
    size_t used=l->used,blocks=l->blocks;
    b->ran_low=0;
    for (c=0;c<b->channels;++c) b->broken|=lsx_pcmdsd_front_ends(b->channel[c]);
    if (b->broken) {
      /* The channels that go on take the same input; the blocks that all
       * have are the last. */
      int short_of=0;
      for (c=0;c<b->channels;++c) {
        used=max(used,l[c].used);
        if (l[c].blocks<blocks) blocks=l[c].blocks;
        short_of|=lsx_pcmdsd_front_ends(b->channel[c]) && l[c].blocks<b->blocks;
      }
      b->low_done=short_of;
    } else {
      for (c=0;c<b->channels;++c) if (l[c].low!=SOX_DSD_NEED_INPUT && l[c].low!=SOX_DSD_DONE) return fail(b,SOX_DSD_NUMERIC_ERROR);
      for (c=1;c<b->channels;++c)
        if (l[c].used!=l->used || l[c].blocks!=l->blocks || l[c].low!=l->low) return fail(b,SOX_DSD_NUMERIC_ERROR);
      b->low_done=l->low==SOX_DSD_DONE;
    }
    b->in_at+=used;
    b->dry=!blocks;
    b->low_n[b->low_w]=blocks;b->low_last[b->low_w]=b->low_done;
    if (two) b->low_w^=1u;
  }
  return SOX_DSD_OK;
}

static void add(lsx_dsd_f64_batch *b,unsigned kind,unsigned c,unsigned part)
{
  b->list[b->tasks++]=(task){(unsigned char)kind,(unsigned char)c,(unsigned char)part};
}
static void plan_back(lsx_dsd_f64_batch *b)
{
  const unsigned from=b->team?!b->mid_w:0;
  unsigned c;
  if (b->back_done || !(b->mid_n[from] || b->mid_last[from])) return;
  b->ran_back=1;
  b->cut=b->mid_n[from];
  for (c=0;c<b->channels;++c)
    if (!(known(b,c,from)<=lsx_pcmdsd_input_limit(b->channel[c]))) /* or unknown */
      b->cut=lsx_pcmdsd_admissible(b->channel[c],b->mid[from]+c*b->mid_words,b->cut);
  for (c=0;c<b->channels;c+=b->paired && c+1<b->channels?2:1) add(b,BACK,c,0);
}
static sox_dsd_status_t plan_shape(lsx_dsd_f64_batch *b)
{
  const unsigned from=b->team?!b->low_w:0;
  unsigned c,k;
  size_t n=0;
  if (!b->low_n[from] && !b->low_last[from]) return SOX_DSD_OK;
  for (c=0;c<b->channels;++c) {
    const size_t words=lsx_pcmdsd_low_words(b->channel[c],b->low_n[from]*b->shape.kept);
    if (c && words!=n) return fail(b,SOX_DSD_NUMERIC_ERROR);
    n=words;
  }
  b->mid_n[b->mid_w]=n;b->mid_last[b->mid_w]=b->low_last[from];
  b->ran_shape=1;
  for (c=0;c<b->channels;++c) b->state[c].before[b->mid_w]=lsx_pcmdsd_clipped(b->channel[c]);
  for (c=0;c<b->channels;++c) for (k=0;k<b->parts;++k) {b->state[c].clipped[k]=0;if (n) add(b,SHAPE,c,k);}
  return SOX_DSD_OK;
}
static void plan_low(lsx_dsd_f64_batch *b)
{
  const unsigned two=b->team!=NULL,from=two?!b->in_w:0;
  unsigned c;
  if (two) {
    if (b->in_at==b->in_n[from] && (b->in_n[b->in_w]==b->batch || b->eof || b->flush)) {
      b->in_n[from]=b->in_at=0;b->in_w^=1u;
    }
  } else if (b->in_at==b->in_n[0]) b->in_n[0]=b->in_at=0;
  b->final=b->eof && (!two || !b->in_n[b->in_w]);
  if (b->low_done || (b->in_at==b->in_n[two?!b->in_w:0] && !b->final && (!b->flush || b->dry))) return;
  b->ran_low=1;
  for (c=0;c<b->channels;++c) add(b,LOW,c,0);
}

sox_dsd_status_t lsx_dsd_f64_batch_advance(lsx_dsd_f64_batch *b,int eof)
{
  unsigned i;
  if (b->error) return b->error;
  if (b->stop) return fail(b,b->stop);
  if (eof) b->eof=1;
  if (b->team) {
    if (b->running) {lsx_dsd_team_wait(b->team,&b->job);b->running=0;}
    if (settle(b)!=SOX_DSD_OK) return b->error;
    if (b->stop) return SOX_DSD_OK;
    b->tasks=0;
    /* the longest tasks first */
    plan_back(b);
    if (plan_shape(b)!=SOX_DSD_OK) return b->error;
    plan_low(b);
    if (b->tasks) {
      b->job.tasks=b->tasks;b->running=1;
      lsx_dsd_team_submit(b->team,&b->job);
    } else if (b->ran_shape || b->ran_back || b->ran_low) return settle(b);
    return SOX_DSD_OK;
  }
  for (i=0;i<3;++i) {
    unsigned k;
    b->tasks=0;
    if (i==0) plan_low(b);
    else if (i==1) {if (plan_shape(b)!=SOX_DSD_OK) return b->error;}
    else plan_back(b);
    for (k=0;k<b->tasks;++k) run(b,k);
    if (settle(b)!=SOX_DSD_OK) return b->error;
  }
  return SOX_DSD_OK;
}

size_t lsx_dsd_f64_batch_space(const lsx_dsd_f64_batch *b)
{
  if (b->eof || b->stop) return 0;
  return b->team?b->batch-b->in_n[b->in_w]:b->in_at?0:b->batch-b->in_n[0];
}
/* Copy one offered block into the staging batch, all channels or none. */
int lsx_dsd_f64_batch_admit(lsx_dsd_f64_batch *b,const double *input,size_t n)
{
  const uint64_t exponent=UINT64_C(0x7ff0000000000000);
  const unsigned channels=b->channels,w=b->in_w;
  unsigned bad=0,c;
  size_t i;
  for (c=0;c<channels;++c) {
    double *to=b->in[w]+c*b->batch+b->in_n[w];
    for (i=0;i<n;++i) {
      uint64_t word;
      memcpy(&word,&input[i*channels+c],sizeof(word));
      bad|=(word&exponent)==exponent;
      memcpy(&to[i],&word,sizeof(word));
    }
  }
  if (bad) return 0;
  b->in_n[w]+=n;
  return 1;
}

size_t lsx_dsd_f64_batch_waiting(const lsx_dsd_f64_batch *b) {return b->out_n-b->out_at;}
size_t lsx_dsd_f64_batch_capacity(const lsx_dsd_f64_batch *b) {return b->stride*8;}
int lsx_dsd_f64_batch_done(const lsx_dsd_f64_batch *b)
{return b->back_done && !b->running && b->out_at==b->out_n;}

size_t lsx_dsd_f64_batch_drain(lsx_dsd_f64_batch *b,sox_sample_t *output,
    sox_dsd_packed_block_t *packed,size_t capacity)
{
  const size_t n=min(capacity,b->out_n-b->out_at);
  const uint8_t *bits=b->out[b->team?!b->out_w:0];
  size_t i;unsigned c;
  if (!n) return 0;
  if (packed) {
    const unsigned offset=(unsigned)(b->out_at%8);
    packed->data=bits+b->out_at/8;
    packed->bytes=b->channels*b->stride-b->out_at/8;
    packed->frames=n;packed->channels=b->channels;
    packed->channel_stride=b->stride;packed->byte_stride=1;
    packed->bit_offset=offset;packed->bit_order=SOX_DSD_PACKED_MSB;
    packed->last_valid_bits=(unsigned)((offset+n-1)%8+1);
  } else for (c=0;c<b->channels;++c) {
    const uint8_t *from=bits+c*b->stride;
    for (i=0;i<n;++i) {
      const size_t at=b->out_at+i;
      output[i*b->channels+c]=(from[at/8]>>(7-at%8))&1u?SOX_SAMPLE_MAX:-SOX_SAMPLE_MAX;
    }
  }
  b->out_at+=n;
  if (b->out_at==b->out_n) b->out_at=b->out_n=0;
  return n;
}

int lsx_dsd_f64_batch_flush(lsx_dsd_f64_batch *b)
{
  const unsigned two=b->team!=NULL;
  if (!b->flush) {b->flush=1;b->dry=0;}
  return b->out_n || b->running || b->stop || !b->dry || b->mid_n[0] || b->mid_n[1] ||
      b->low_n[0] || b->low_n[1] || b->in_n[two?!b->in_w:0]!=b->in_at || (two && b->in_n[b->in_w]);
}
uint64_t lsx_dsd_f64_batch_failed_at(const lsx_dsd_f64_batch *b) {return b->failed_at;}

int lsx_dsd_f64_batch_quiesce(lsx_dsd_f64_batch *b)
{
  if (!b->running) return 0;
  lsx_dsd_team_wait(b->team,&b->job);b->running=0;
  return 1;
}

void lsx_dsd_f64_batch_destroy(lsx_dsd_f64_batch *b)
{
  unsigned i;
  if (!b) return;
  if (b->running) lsx_dsd_team_wait(b->team,&b->job);
  for (i=0;i<2;++i) {
    lsx_dsd_free(b->in[i]);lsx_dsd_free(b->low[i]);lsx_dsd_free(b->mid[i]);lsx_dsd_free(b->out[i]);
  }
  lsx_dsd_free(b->scratch);lsx_dsd_free(b->list);lsx_dsd_free(b);
}

lsx_dsd_f64_batch *lsx_dsd_f64_batch_create(lsx_pcmdsd *const *channel,unsigned channels,
    uint32_t source_hz,uint32_t native_hz,struct lsx_dsd_team *team)
{
  const unsigned threads=lsx_dsd_team_size(team),sets=team?2:1;
  lsx_dsd_f64_batch *b;
  lsx_rate_f64_blocks shape={0,0,0,0};
  size_t pending=0,batch,low,mid,stride,scratch,words;
  unsigned c,i,parts,blocks,tasks;
  if (!channels || channels>64) return NULL;
  for (c=0;c<channels;++c) {
    lsx_rate_f64_blocks one;
    if (!lsx_pcmdsd_split(channel[c],0) || !lsx_pcmdsd_low_query(channel[c],&one) ||
        (c && memcmp(&one,&shape,sizeof(one)))) return NULL;
    shape=one;
    pending=max(pending,lsx_pcmdsd_back_pending(channel[c]));
  }
  blocks=team?TEAM_BLOCKS:SERIAL_BLOCKS;
  parts=team?min(MAX_PARTS,max(1u,threads/channels)):1;
  words=(size_t)blocks*shape.kept;
  batch=(size_t)(((uint64_t)words*source_hz+native_hz-1)/native_hz);
  if (!batch) batch=1;
  low=(size_t)(blocks-1)*shape.hop+shape.window;
  mid=words;
  stride=(words+pending)/8+16;
  scratch=(size_t)channels*parts*shape.scratch;
  tasks=channels*(parts+2);
  if (!lsx_dsd_memory_fits((uint64_t)channels*sets*((batch+low+mid)*sizeof(double)+stride)+
      scratch*sizeof(double)+sizeof(*b)+channels*sizeof(lane)+tasks*sizeof(task))) return NULL;
  b=lsx_dsd_calloc(1,sizeof(*b)+channels*sizeof(lane));
  if (!b) return NULL;
  memcpy(b->channel,channel,channels*sizeof(*channel));
  b->channels=channels;b->parts=parts;b->blocks=blocks;b->shape=shape;
  b->source_hz=source_hz;b->native_hz=native_hz;
  b->team=team;b->job.task=run;b->job.context=b;
  b->batch=batch;b->low_words=low;b->mid_words=mid;b->stride=stride;
  b->paired=channels>1 && lsx_pcmdsd_back_pair_supported(channel[0],channel[1]) &&
      (lsx_pcmdsd_back_pair_free(channel[0]) || (channels%2==0 && channels/2%threads==0)) &&
      /* one channel by itself is faster, but costs more processor time */
      !(threads>=2*channels+2 && lsx_pcmdsd_back_single(channel[0]));
  b->scratch=lsx_dsd_malloc(scratch*sizeof(double));
  b->list=lsx_dsd_malloc(tasks*sizeof(task));
  for (i=0;i<sets;++i) {
    b->in[i]=lsx_dsd_malloc(channels*batch*sizeof(double));
    b->low[i]=lsx_dsd_malloc(channels*low*sizeof(double));
    b->mid[i]=lsx_dsd_malloc(channels*mid*sizeof(double));
    b->out[i]=lsx_dsd_malloc(channels*stride);
    if (!b->in[i] || !b->low[i] || !b->mid[i] || !b->out[i]) goto fail;
  }
  if (!b->scratch || !b->list) goto fail;
  for (c=0;c<channels;++c) {
    lsx_pcmdsd_split(channel[c],1);
    if (team) lsx_pcmdsd_concurrent(channel[c],c,channels);
  }
  return b;
fail:
  lsx_dsd_f64_batch_destroy(b);
  return NULL;
}
