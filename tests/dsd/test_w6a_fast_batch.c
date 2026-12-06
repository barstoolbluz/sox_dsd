/* Production-linked differential oracle. Wrappers record actual admitted
 * words and failure order; observers exist only within a quiescent-owned
 * channel call and are removed before the next checkpoint. The injected
 * refusals are strictly optional worker faults, not altered DSP results. */
#define _GNU_SOURCE
#include "dsd_f64.h"
#include "pcmdsd.h"
#include "dsd_packed.h"
#include "sox_i.h"
#include <assert.h>
#include <fenv.h>
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define INPUT 256u
#define OUTPUT 512u
#define MAX_CALLS 20000u
#define COUNT 4097u
#define CHECK(x) do{++checks;if(!(x)){fprintf(stderr,"FAIL %s:%d %s\n",__FILE__,__LINE__,#x);exit(2);}}while(0)
static uint64_t checks;
static unsigned fault_mode; /* 1 reserve before work, 2 late reserve, 3 late FP, 4 startup FP */
static atomic_uint worker_calls;
static unsigned save_calls;
static unsigned forced_ahead;
static const lsx_pcmdsd *lane[2];
typedef struct {
  size_t offered,capacity,used,made,native;int finish;sox_dsd_status_t status;
  double input[INPUT],words[OUTPUT];uint8_t bits[OUTPUT/8];
} call;
typedef struct {call *v;size_t n,cap;} calls;
static calls traces[2];
static void require_trace_capacity(calls *t)
{
  if(t->n==t->cap){size_t cap=t->cap?t->cap*2:64; if(cap>MAX_CALLS)cap=MAX_CALLS;
    if(t->n==cap)abort();call *v=realloc(t->v,cap*sizeof(*v));if(!v)abort();t->v=v;t->cap=cap;}
}
static void observed(void *opaque,const double *v,size_t n)
{
  call *r=opaque;if(n>OUTPUT-r->native)abort();
  memcpy(r->words+r->native,v,n*sizeof(*v));r->native+=n;
}
sox_dsd_status_t __real_lsx_pcmdsd_pump_packed(lsx_pcmdsd *,const double *,size_t *,uint8_t *,size_t *,int);
sox_dsd_status_t __wrap_lsx_pcmdsd_pump_packed(lsx_pcmdsd *p,const double *in,size_t *ni,uint8_t *out,size_t *no,int finish)
{
  unsigned c=p==lane[0]?0:p==lane[1]?1:2;
  if(c>1)return __real_lsx_pcmdsd_pump_packed(p,in,ni,out,no,finish);
  calls *t=&traces[c];require_trace_capacity(t);call *r=&t->v[t->n++];memset(r,0,sizeof(*r));
  r->offered=*ni;r->capacity=*no;r->finish=finish;
  if(*ni>INPUT || *no>OUTPUT)abort();if(*ni)memcpy(r->input,in,*ni*sizeof(*in));
  if(forced_ahead && c==0 && omp_in_parallel() && t->n==forced_ahead){
    struct timespec delay={0,5000000};nanosleep(&delay,NULL);
  }
  lsx_pcmdsd_observe_admitted(p,observed,r);
  r->status=__real_lsx_pcmdsd_pump_packed(p,in,ni,out,no,finish);
  lsx_pcmdsd_observe_admitted(p,NULL,NULL);
  r->used=*ni;r->made=*no;if(*no)memcpy(r->bits,out,(*no+7)/8);
  if(c==1 && omp_in_parallel() && omp_get_thread_num()==1)
    atomic_fetch_add_explicit(&worker_calls,1,memory_order_relaxed);
  return r->status;
}
int __real_lsx_pcmdsd_fast_save(const lsx_pcmdsd *,lsx_pcmdsd_fast_checkpoint **,const lsx_pcmdsd_fast_checkpoint *,size_t);
int __wrap_lsx_pcmdsd_fast_save(const lsx_pcmdsd *p,lsx_pcmdsd_fast_checkpoint **b,const lsx_pcmdsd_fast_checkpoint *prev,size_t budget)
{
  ++save_calls;
  if((fault_mode==1 && save_calls==1) || (fault_mode==2 && save_calls==12))return 0;
  return __real_lsx_pcmdsd_fast_save(p,b,prev,budget);
}
pcm_f64_status __real_pcm_f64_check_dsp_env(void);
pcm_f64_status __wrap_pcm_f64_check_dsp_env(void)
{
  if(omp_in_parallel() && omp_get_thread_num()==1 && (fault_mode==4 ||
      (fault_mode==3 && atomic_load_explicit(&worker_calls,memory_order_relaxed)>=11)))return PCM_F64_NUMERIC;
  return __real_pcm_f64_check_dsp_env();
}

typedef struct {uint8_t *bits;size_t n,cap;uint64_t calls;unsigned stop_at,fp_at;int stopped;uint64_t stopped_frame;} sink;
static bool publish(void *opaque,const sox_dsd_packed_block_t *packed,size_t n,size_t used)
{
  sink *s=opaque;
  ++s->calls;
  if(n){CHECK(lsx_dsd_packed_validate(packed));CHECK(packed->frames==n && packed->channels==2);}
  if(s->stop_at && s->calls==s->stop_at && !s->stopped){s->stopped=1;s->stopped_frame=s->n;return false;}
  if(s->n+2*n>s->cap){size_t cap=s->cap?s->cap*2:2048;while(cap<s->n+2*n)cap*=2;
    uint8_t *b=realloc(s->bits,cap);CHECK(b!=NULL);s->bits=b;s->cap=cap;}
  for(size_t i=0;i<n;++i)for(unsigned c=0;c<2;++c)s->bits[s->n++]=(uint8_t)lsx_dsd_packed_bit(packed,i,c);
  if(s->fp_at && s->calls==s->fp_at)CHECK(!fesetround(FE_DOWNWARD));
  return used || n;
}
typedef struct {
  calls trace[2];sink out;lsx_pcmdsd_report report[2];uint8_t state[2][512];size_t state_size[2];
  uint64_t source,encoded,batches,worker,accepted,handbacks;size_t peak;
  sox_dsd_status_t rc;uint64_t stops,rollback_observed;
} result;
/* In terminal failures, the trace contains all attempted speculative calls.
 * For a sink STOP that resumes, discard its speculative suffix at join.
 * The full continuation is then checked against an independently run serial
 * coordinator; no replayed channel-zero DSP call is permitted. */
static result run(const char *id,uint32_t native,uint32_t sr,const double *input,
    size_t n,int parallel,unsigned fault,unsigned stop_at,unsigned fp_at,int resume)
{
  lsx_dsd_f64_encoder e={0};result r={0};size_t base=0;
  r.out.stop_at=stop_at;r.out.fp_at=fp_at;fault_mode=parallel?fault:0;
  save_calls=0;forced_ahead=parallel?(stop_at?stop_at:fp_at?fp_at:100):0;
  atomic_init(&worker_calls,0);memset(traces,0,sizeof(traces));
  CHECK(!fesetround(FE_TONEAREST));sox_globals.use_threads=parallel;
  CHECK(lsx_dsd_f64_encode_init_selected(&e,sr,native,2,.5,1.,0,id,0)==SOX_DSD_OK);
  lane[0]=e.channel[0];lane[1]=e.channel[1];
  if(parallel)CHECK(lsx_dsd_f64_enable_fast_batch(&e));
  r.rc=SOX_DSD_OK;
  while(base<n){size_t group=n-base<INPUT?n-base:INPUT,consumed=0;uint64_t generation=e.source_frames;
    while(consumed<group){size_t take=group-consumed,made=OUTPUT;sox_dsd_packed_block_t packed;
      if(e.fast_batch){size_t prior0=traces[0].n,prior1=traces[1].n;
        lsx_dsd_f64_batch_result st=lsx_dsd_f64_encode_batch(&e,input+2*(base+consumed),&take,generation,consumed,publish,&r.out,&r.rc);
        if(st!=LSX_DSD_BATCH_DECLINED){consumed+=take;
          if(st==LSX_DSD_BATCH_DSP_ERROR)goto done;
          if(st==LSX_DSD_BATCH_STOP){++r.stops;
            if(!resume)goto done;
            CHECK(r.out.stopped);size_t actual=traces[0].n-prior0;
            CHECK(traces[1].n>=prior1+actual);r.rollback_observed+=traces[1].n-(prior1+actual);
            traces[1].n=prior1+actual;continue;
          }
          continue;
        }
      }
      r.rc=lsx_dsd_f64_encode_process_owned_packed(&e,input+2*(base+consumed),&take,generation,consumed,&packed,&made);
      if(r.rc!=SOX_DSD_NEED_INPUT && r.rc!=SOX_DSD_NEED_OUTPUT)goto done;
      consumed+=take;
      if(!publish(&r.out,&packed,made,take)){++r.stops;if(!resume)goto done;CHECK(r.out.stopped);}
    }
    base+=group;
  }
  for(;;){size_t made=OUTPUT;sox_dsd_packed_block_t p;
    r.rc=lsx_dsd_f64_encode_finish_packed(&e,&p,&made);
    if(r.rc!=SOX_DSD_DONE && r.rc!=SOX_DSD_NEED_OUTPUT)goto done;
    if(made)CHECK(publish(&r.out,&p,made,0));
    if(r.rc==SOX_DSD_DONE)break;
    CHECK(made);
  }
 done:
  /* STOP is not a DSP rejection; normalize the last serial NEED_* result
   * to the explicit batch STOP status for the witness. */
  if(r.stops && !resume)r.rc=SOX_DSD_OK;
  CHECK(!fesetround(FE_TONEAREST));
  for(unsigned c=0;c<2;++c){r.trace[c]=traces[c];CHECK(lsx_pcmdsd_report_get(e.channel[c],&r.report[c])==SOX_DSD_OK);
    r.state_size[c]=lsx_pcmdsd_fast_state_get(e.channel[c],r.state[c],sizeof(r.state[c]));CHECK(r.state_size[c]>0);}
  r.source=e.source_frames;r.encoded=e.encoded_frames;r.batches=e.batch_calls;
  r.worker=e.batch_worker_steps;r.accepted=e.batch_accepted_steps;r.handbacks=e.batch_handbacks;r.peak=e.batch_peak_checkpoint_bytes;
  lsx_dsd_f64_encode_destroy(&e);lane[0]=lane[1]=NULL;return r;
}
static void compare(result *a,result *b,int terminal)
{
  CHECK(a->rc==b->rc);CHECK(a->source==b->source);CHECK(a->encoded==b->encoded);
  CHECK(a->out.n==b->out.n);CHECK(a->out.calls==b->out.calls);CHECK(!memcmp(a->out.bits,b->out.bits,a->out.n));
  CHECK(a->stops==b->stops);CHECK(a->out.stopped_frame==b->out.stopped_frame);
  for(unsigned c=0;c<2;++c){
    CHECK(b->trace[c].n>=a->trace[c].n);if(!terminal || c==0)CHECK(b->trace[c].n==a->trace[c].n);
    for(size_t i=0;i<a->trace[c].n;++i){const call *x=&a->trace[c].v[i],*y=&b->trace[c].v[i];
      CHECK(x->offered==y->offered && x->capacity==y->capacity && x->finish==y->finish && x->used==y->used && x->made==y->made && x->native==y->native && x->status==y->status);
      CHECK(!memcmp(x->input,y->input,x->offered*sizeof(double)));CHECK(!memcmp(x->words,y->words,x->native*sizeof(double)));CHECK(!memcmp(x->bits,y->bits,(x->made+7)/8));
    }
    CHECK(!memcmp(&a->report[c],&b->report[c],sizeof(a->report[c])));
    CHECK(a->state_size[c]==b->state_size[c]);CHECK(!memcmp(a->state[c],b->state[c],a->state_size[c]));
  }
  CHECK(b->peak<=16u*1024u*1024u);
}
static void release(result *r){for(unsigned c=0;c<2;++c)free(r->trace[c].v);free(r->out.bits);}
int main(void)
{
  const char *ids[]={LSX_DSD_V3_DSD64_ID,lsx_dsd_encode_id_SDM10,LSX_DSD_V3_DSD128_ID,LSX_DSD_R5_DSD256_ID};
  uint32_t rates[]={2822400u,2822400u,5644800u,11289600u};double *pcm=malloc(2*COUNT*sizeof(*pcm));
  CHECK(pcm!=NULL);unsigned cases=0,rollbacks=0,handbacks=0;
  omp_set_dynamic(0);omp_set_num_threads(2);
  for(unsigned prof=0;prof<4;++prof)for(unsigned scenario=0;scenario<11;++scenario){
    unsigned fault=0,stop=0,fp=0;int resume=0,terminal=0;
    uint32_t src=scenario==1?48000u:44100u;
    size_t n=COUNT;
    for(size_t i=0;i<n;++i){pcm[2*i]=.16*sin((double)i*.071);pcm[2*i+1]=.13*cos((double)i*.113);}
    if(scenario==2 || scenario==3 || scenario==4){unsigned c=scenario==2?0:1;for(size_t i=1537;i<1793;++i){pcm[2*i+c]=4.;if(scenario==4)pcm[2*i]=4.;}terminal=1;}
    if(scenario==5){pcm[2*1537+1]=NAN;terminal=1;}
    if(scenario==6){stop=150;terminal=1;}
    if(scenario==7){stop=150;resume=1;}
    if(scenario==8){fp=150;terminal=1;}
    if(scenario==9)fault=2;
    if(scenario==10)fault=3;
    result a=run(ids[prof],rates[prof],src,pcm,n,0,0,stop,fp,resume);
    result b=run(ids[prof],rates[prof],src,pcm,n,1,fault,stop,fp,resume);
    compare(&a,&b,terminal);
    if(scenario==2 || scenario==3 || scenario==4 || scenario==5 || scenario==8)CHECK(a.rc==SOX_DSD_NUMERIC_ERROR || a.rc==SOX_DSD_UNSUPPORTED);
    else if(!stop || resume)CHECK(a.rc==SOX_DSD_DONE);
    CHECK(b.worker>0);if(fault){CHECK(b.handbacks>0);++handbacks;}
    if(b.rollback_observed || b.trace[1].n>a.trace[1].n)++rollbacks;
    printf("CASE %u profile=%u scenario=%u rc=%d source=%llu native=%llu batches=%llu worker=%llu accepted=%llu handbacks=%llu extra_secondary=%zu resumed_suffix=%llu peak=%zu\n",++cases,prof,scenario,a.rc,(unsigned long long)a.source,(unsigned long long)a.encoded,(unsigned long long)b.batches,(unsigned long long)b.worker,(unsigned long long)b.accepted,(unsigned long long)b.handbacks,b.trace[1].n-a.trace[1].n,(unsigned long long)b.rollback_observed,b.peak);fflush(stdout);release(&a);release(&b);
  }
  /* Optional startup failures must leave exactly the ordinary serial mode. */
  for(unsigned fault=1;fault<=4;fault+=3){result a=run(ids[0],rates[0],44100,pcm,COUNT,0,0,0,0,0);result b=run(ids[0],rates[0],44100,pcm,COUNT,1,fault,0,0,0);compare(&a,&b,0);CHECK(!b.worker && !b.batches);printf("STARTUP fault=%u worker=%llu batches=%llu\n",fault,(unsigned long long)b.worker,(unsigned long long)b.batches);release(&a);release(&b);}
  CHECK(rollbacks>0);CHECK(handbacks==8);printf("PASS cases=%u startup=2 rollbacks=%u handbacks=%u checks=%llu\n",cases,rollbacks,handbacks,(unsigned long long)checks);free(pcm);return 0;
}
