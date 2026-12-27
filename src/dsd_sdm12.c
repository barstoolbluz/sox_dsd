#include "sox_i.h"
/* Stream ownership, block alignment and CPU allocation; no search changes. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "dsd_sdm12.h"
#include "sdm12/r7/frozen.h"
#include "sdm12/r16/beam12_speculative.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#ifdef BEAM12_X86_BACKENDS
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <errno.h>
#endif
extern int beam12_scalar_process(const BeamConfig *,BeamState *,const double *,size_t,size_t,int8_t *,size_t *);
extern _Thread_local unsigned beam12_actual_workers;

struct lsx_sdm12_stream {
  const BeamConfig *config;
  BeamState state;
  double input[LSX_SDM12_BLOCK+LSX_SDM12_LOOKAHEAD];
  double tail[LSX_SDM12_LOOKAHEAD];
  int8_t output[LSX_SDM12_BLOCK];
  size_t input_n, output_pos, output_n;
  unsigned requested, allocated, min_workers, max_workers;
  unsigned pair_workers;
  int pair_configured, pair_active;
  uint64_t calls;
  const char *allocation_reason, *call_reason, *shortfall_reason;
  int scalar, ended, error;
#ifdef BEAM12_X86_BACKENDS
  cpu_set_t mask, pair_mask;
#endif
};

#ifdef BEAM12_X86_BACKENDS
/* The kernel assigns workers to distinct entries of its calling thread's
 * affinity mask. Use a single representative per physical core, then
 * allocate disjoint equal-sized groups to concurrent channel flows. If topology
 * cannot be read, use serial operation rather than silently share cores. */
static int core_identity(int cpu, int *first)
{
  char path[128]; FILE *f; int value, next;
  snprintf(path,sizeof(path),"/sys/devices/system/cpu/cpu%d/topology/thread_siblings_list",cpu);
  f=fopen(path,"r"); if (!f) return 0;
  next=fscanf(f,"%d",&value); fclose(f);
  if (next!=1 || value<0 || value>=CPU_SETSIZE) return 0;
  *first=value; return 1;
}
/* Enumerate from one creator mask, once per plan, with the same physical
 * core representatives as the existing serial allocation. */
static unsigned physical_cpus(int cpus[CPU_SETSIZE],const char **reason)
{
  cpu_set_t allowed,seen;
  unsigned n=0;int c,core;
  CPU_ZERO(&seen);
  if (sched_getaffinity(0,sizeof(allowed),&allowed)) {
    *reason="cannot read CPU affinity";return 0;
  }
  for (c=0;c<CPU_SETSIZE;++c) if (CPU_ISSET(c,&allowed)) {
    if (!core_identity(c,&core)) {
      *reason="unreadable physical-core topology (thread_siblings_list)";return 0;
    }
    if (!CPU_ISSET(core,&seen)) {CPU_SET(core,&seen);cpus[n++]=c;}
  }
  return n;
}
static void allocate_cores(lsx_sdm12_stream *p,unsigned channel,unsigned channels)
{
  int cpus[CPU_SETSIZE];unsigned n,per,i;
  CPU_ZERO(&p->mask);
  if (!p->requested) return;
  if (p->scalar) {p->allocation_reason="forced scalar backend";return;}
  n=physical_cpus(cpus,&p->allocation_reason);
  if (!n) return;
  per=n/channels;
  if (per<=p->requested) p->allocation_reason=channels>1 ?
    "creator-thread affinity permits too few physical cores per concurrent channel (possibly OpenMP binding)" :
    "creator-thread affinity permits too few physical cores (possibly OpenMP binding)";
  if (per>p->requested+1) per=p->requested+1;
  if (per<2) return;
  for (i=0;i<per;++i) CPU_SET(cpus[channel*per+i],&p->mask);
  p->allocated=per-1;
}
#endif

int lsx_sdm12_stream_create(unsigned controller,unsigned workers,unsigned channel,
    unsigned channels,int scalar,lsx_sdm12_stream **out)
{
  lsx_sdm12_stream *p; int rc;
  if (!out) return BEAM_ARGUMENT;
  *out=NULL;
  if (controller>=sizeof(frozen_configs)/sizeof(*frozen_configs) || workers>3 ||
      !channels || channel>=channels || (scalar!=0 && scalar!=1)) return BEAM_ARGUMENT;
  p=lsx_dsd_calloc(1,sizeof(*p)); if (!p) return BEAM_STATE;
  p->config=&frozen_configs[controller];p->scalar=scalar;p->requested=workers;
  rc=beam12_init(&p->state);
  if (rc) {lsx_dsd_free(p);return rc;}
#ifdef BEAM12_X86_BACKENDS
  if (strstr(beam12_speculative_backend(),"speculative")) allocate_cores(p,channel,channels);
  else p->allocation_reason="AVX-512 speculative backend unavailable";
#else
  p->allocation_reason="portable-only build (no AVX-512 speculative backend)";
#endif
  *out=p;return BEAM_OK;
}
void lsx_sdm12_stream_destroy(lsx_sdm12_stream *p) {lsx_dsd_free(p);}
/* Opt in only after both native stereo streams have been created with
 * their original serial allocation. The disjoint pair is an alternate
 * call-scoped allocation; a refused team still uses the original masks.
 * No worker is persistent: R16 creates and joins every worker within a
 * synchronous encode() invocation. Neither mask owns a worker handle. */
int lsx_sdm12_stream_prepare_pair(lsx_sdm12_stream *a,lsx_sdm12_stream *b)
{
#ifdef BEAM12_X86_BACKENDS
  int cpus[CPU_SETSIZE];const char *reason=NULL;unsigned n,per,i;
  if (!a || !b || a==b || !a->allocated || !b->allocated ||
      a->requested!=b->requested || a->config!=b->config ||
      a->pair_active || b->pair_active || a->pair_configured || b->pair_configured ||
      a->state.samples || b->state.samples || a->input_n || b->input_n ||
      a->ended || b->ended || a->error || b->error) return 0;
  n=physical_cpus(cpus,&reason);
  per=n/2;
  if (per>a->requested+1) per=a->requested+1;
  if (!per) return 0;
  CPU_ZERO(&a->pair_mask);CPU_ZERO(&b->pair_mask);
  for (i=0;i<per;++i) {
    CPU_SET(cpus[i],&a->pair_mask);
    CPU_SET(cpus[per+i],&b->pair_mask);
  }
  a->pair_workers=b->pair_workers=per-1;
  a->pair_configured=b->pair_configured=1;
  return 1;
#else
  (void)a;(void)b;return 0;
#endif
}
int lsx_sdm12_stream_pair_ready(const lsx_sdm12_stream *p)
{
#ifdef BEAM12_X86_BACKENDS
  cpu_set_t allowed,subset;
  if (!p || !p->pair_configured || p->pair_active ||
      sched_getaffinity(0,sizeof(allowed),&allowed)) return 0;
  CPU_AND(&subset,&allowed,&p->pair_mask);
  return CPU_EQUAL(&subset,&p->pair_mask);
#else
  (void)p;return 0;
#endif
}
void lsx_sdm12_stream_pair_active(lsx_sdm12_stream *p,int active)
{
  if (p && p->pair_configured) p->pair_active=!!active;
}
/* All snapshots are taken at quiescent call boundaries. Worker-owned
 * serial streams are still refused unless explicitly paired. The transient
 * call scope is never captured; rollback runs after the team has joined. */
size_t lsx_sdm12_stream_checkpoint_bytes(void)
{return sizeof(lsx_sdm12_stream);}
int lsx_sdm12_stream_checkpoint_safe(const lsx_sdm12_stream *p)
{
  return p && !p->pair_active && (!p->allocated || p->pair_configured);
}
int lsx_sdm12_stream_save(const lsx_sdm12_stream *p, lsx_sdm12_stream **backup)
{
    if (!backup || !lsx_sdm12_stream_checkpoint_safe(p)) return 0;
    if (!*backup && !(*backup=lsx_dsd_malloc(sizeof(**backup)))) return 0;
    memcpy(*backup,p,sizeof(*p));
    return 1;
}
void lsx_sdm12_stream_restore(lsx_sdm12_stream *p, const lsx_sdm12_stream *backup)
{
    memcpy(p,backup,sizeof(*p));
}
size_t lsx_sdm12_stream_pending(const lsx_sdm12_stream *p)
{return p && !p->error?p->output_n-p->output_pos:0;}

size_t lsx_sdm12_stream_space(const lsx_sdm12_stream *p)
{
  return p && !p->ended && !p->error ? sizeof(p->input)/sizeof(*p->input)-p->input_n:0;
}
int lsx_sdm12_stream_push(lsx_sdm12_stream *p,const double *in,size_t *n)
{
  size_t i,take;
  if (!p || !n) return BEAM_ARGUMENT;
  take=*n;*n=0;
  if (p->error) return p->error;
  if (p->ended || (take && !in)) return p->error=BEAM_ARGUMENT;
  if (take>lsx_sdm12_stream_space(p)) take=lsx_sdm12_stream_space(p);
  for (i=0;i<take;++i) if (!isfinite(in[i]) || fabs(in[i])>.5) return p->error=BEAM_INPUT;
  if (take) memcpy(p->input+p->input_n,in,take*sizeof(*in));
  p->input_n+=take;*n=take;return BEAM_OK;
}
int lsx_sdm12_stream_end(lsx_sdm12_stream *p,const double *tail)
{
  size_t i;
  if (!p) return BEAM_ARGUMENT;
  if (p->error) return p->error;
  if (p->ended) return tail ? BEAM_ARGUMENT : BEAM_OK;
  if (tail) {
    for (i=0;i<LSX_SDM12_LOOKAHEAD;++i)
      if (!isfinite(tail[i]) || fabs(tail[i])>.5) return p->error=BEAM_INPUT;
    memcpy(p->tail,tail,sizeof(p->tail));
  }
  p->ended=1;return BEAM_OK;
}
static int encode(lsx_sdm12_stream *p,size_t commit,size_t *done,unsigned *workers)
{
  int rc;
  size_t available=commit+LSX_SDM12_LOOKAHEAD;
  *done=0;*workers=0;
  p->call_reason=p->allocation_reason;
  if (p->scalar) return beam12_scalar_process(p->config,&p->state,p->input,available,commit,p->output,done);
#ifdef BEAM12_X86_BACKENDS
  if ((p->allocated || p->pair_active) && commit>=4096) {
    const cpu_set_t *mask=p->pair_active?&p->pair_mask:&p->mask;
    unsigned allocated=p->pair_active?p->pair_workers:p->allocated;
    const char *reason=p->pair_active?
        (allocated<p->requested?"native stereo physical-core budget partitions speculative workers":NULL):
        p->allocation_reason;
    cpu_set_t original,subset; int cancel;
    /* The actual effect thread may be narrower than the creator (e.g.
     * OpenMP binding). Never expand that thread's allowed CPU mask. Pin a
     * paired zero-worker kernel call as well, to its single assigned core. */
    p->call_reason="cannot disable thread cancellation for speculative call";
    if (!pthread_setcancelstate(PTHREAD_CANCEL_DISABLE,&cancel)) {
      p->call_reason="cannot read effect-thread affinity";
      if (!sched_getaffinity(0,sizeof(original),&original)) {
        CPU_AND(&subset,&original,mask);
        p->call_reason="effect-thread affinity or OpenMP binding restricts allocated cores";
        if (CPU_COUNT(&subset)>(allocated?1:0)) {
          if (!sched_setaffinity(0,sizeof(subset),&subset)) {
            rc=beam12_process_speculative(p->config,&p->state,p->input,available,commit,p->output,done,allocated);
            *workers=beam12_actual_workers;
            p->call_reason=*workers<allocated ?
                (CPU_COUNT(&subset)<(int)allocated+1 ?
                 "effect-thread affinity or OpenMP binding restricts allocated cores" :
                 "R16 scheduler ran fewer workers (thread creation, FP admission or runtime resource limit)") :
                reason;
            if (sched_setaffinity(0,sizeof(original),&original)) rc=BEAM_ENV;
            pthread_setcancelstate(cancel,NULL);
            return rc;
          }
          p->call_reason="cannot set effect-thread CPU affinity";
        }
      }
      pthread_setcancelstate(cancel,NULL);
    }
  }
#endif
  rc=beam12_process_speculative(p->config,&p->state,p->input,available,commit,p->output,done,0);
  return rc;
}
int lsx_sdm12_stream_read(lsx_sdm12_stream *p,int8_t *out,size_t *n)
{
  size_t capacity, produced=0;
  if (!p || !n) return BEAM_ARGUMENT;
  capacity=*n;*n=0;
  if (p->error) return p->error;
  if (capacity && !out) return p->error=BEAM_ARGUMENT;
  while (produced<capacity) {
    if (p->output_pos<p->output_n) {
      size_t count=p->output_n-p->output_pos;
      if (count>capacity-produced) count=capacity-produced;
      memcpy(out+produced,p->output+p->output_pos,count);
      p->output_pos+=count;produced+=count;
      continue;
    }
    p->output_pos=p->output_n=0;
    if (p->input_n==LSX_SDM12_BLOCK+LSX_SDM12_LOOKAHEAD || (p->ended && p->input_n)) {
      size_t commit=p->input_n,available,done=0;unsigned workers=0;int rc;
      if (commit>LSX_SDM12_BLOCK) commit=LSX_SDM12_BLOCK;
      available=commit+LSX_SDM12_LOOKAHEAD;
      if (p->input_n<available) memcpy(p->input+p->input_n,p->tail,(available-p->input_n)*sizeof(double));
      rc=encode(p,commit,&done,&workers);
      if (commit>=4096) {
        if (!p->calls || workers<p->min_workers) {
          p->min_workers=workers;
          p->shortfall_reason=workers<p->requested ? p->call_reason : NULL;
        }
        if (workers>p->max_workers) p->max_workers=workers;
        if (p->calls<UINT64_MAX) ++p->calls;
      }
      if (rc || done!=commit) return p->error=rc?rc:BEAM_INVARIANT;
      p->input_n-=commit;
      memmove(p->input,p->input+commit,p->input_n*sizeof(double));
      p->output_n=commit;continue;
    }
    break;
  }
  *n=produced;return BEAM_OK;
}
int lsx_sdm12_stream_done(const lsx_sdm12_stream *p)
{return p && !p->error && p->ended && !p->input_n && p->output_pos==p->output_n;}
const char *lsx_sdm12_stream_backend(const lsx_sdm12_stream *p)
{return !p?NULL:p->scalar?"scalar-r1":strstr(beam12_speculative_backend(),"speculative")?"avx512-r16-full":beam12_speculative_backend();}
int lsx_sdm12_stream_state(const lsx_sdm12_stream *p,BeamState *s)
{if (!p || !s) return BEAM_ARGUMENT;*s=p->state;return BEAM_OK;}
void lsx_sdm12_stream_workers(const lsx_sdm12_stream *p,unsigned *lo,unsigned *hi,uint64_t *calls)
{if (lo) *lo=p?p->min_workers:0;if (hi) *hi=p?p->max_workers:0;if (calls) *calls=p?p->calls:0;}

const char *lsx_sdm12_stream_shortfall_reason(const lsx_sdm12_stream *p)
{ return p ? p->shortfall_reason : NULL; }
