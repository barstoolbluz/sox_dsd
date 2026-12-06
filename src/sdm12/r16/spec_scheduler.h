/* Included only by beam12_plan.c, after the frozen R8 planner and commit.
 * All jobs have a single producer and one dedicated consumer. Publication
 * and reclamation are governed by release/acquire on phase; stop is separate.
 * No worker ever owns caller state or output. */
#include <pthread.h>
#include <stdatomic.h>
#include <sched.h>
#include <stdlib.h>
#define SPEC_MIN_COMMIT 4096u
#ifndef SPEC_WAIT_SPINS
#define SPEC_WAIT_SPINS 256u
#endif
#ifndef SPEC_IDLE_SPINS
#define SPEC_IDLE_SPINS 512u
#endif
enum {SPEC_IDLE=0,SPEC_RUN=1,SPEC_DONE=2};
typedef struct {
 _Alignas(64) _Atomic unsigned phase;
 _Atomic unsigned stop;
 _Atomic unsigned request;
 _Atomic unsigned startup; /* 0 starting, 1 FP-admitted, 2 rejected */
 PlanFn fn;
 PlanRoot source_root;
 const double *source_input;
 size_t offset;
 uint32_t predicted;
 unsigned want;
 _Alignas(64) PlanRoot predicted_root;
 PlanResult result;
 PlanCursor cursor;
 int root_valid;
 _Alignas(64) PlanScratch scratch;
} SpecWorker;
#ifdef BEAM9_STATS
/* Caller-thread-local diagnostics only; never mutated by worker threads. */
static _Thread_local uint64_t spec_stats[10];
static _Thread_local uint64_t handoff_stats[8];
__attribute__((visibility("default"))) void beam12_r10_stats(uint64_t out[8]){if(out)memcpy(out,handoff_stats,sizeof handoff_stats);}
#define HSTAT(I,N) (handoff_stats[I]+=(N))
__attribute__((visibility("default"))) void beam12_spec_stats(uint64_t out[10]){if(out)memcpy(out,spec_stats,sizeof spec_stats);}
#define STAT(I,N) (spec_stats[I]+=(N))
#define RESET_STATS() do{memset(spec_stats,0,sizeof spec_stats);memset(handoff_stats,0,sizeof handoff_stats);}while(0)
#else
#define STAT(I,N) ((void)0)
#define HSTAT(I,N) ((void)0)
#define RESET_STATS() ((void)0)
#endif
/* A worker reconstructs its own predicted root, off the caller's critical
 * path. Only the ordered reference recurrence and population are used.
 * The caller independently commits and compares every resulting root word. */
static int predict_root(const BeamConfig *p,const PlanRoot *source,const double *in,uint32_t bits,PlanRoot *out){
 *out=*source;
 for(unsigned j=0;j<32;j++){
  double t[12];uint32_t roll,pop;int q=(bits>>j)&1?1:-1;
  if(!next(p,out->s,in[j],q,t)||!population(out->rolling,out->pop,q,out->samples,&roll,&pop))return 0;
  memcpy(out->s,t,sizeof t);out->rolling=roll;out->pop=pop;out->samples++;
 }
 return 1;
}
static void *spec_worker_main(void *arg){
 SpecWorker *w=arg;int valid=env();unsigned idle=0;
 /* A successful pthread_create is not a numerical admission. Publish the
  * startup decision before receiving any job; rejected workers own no DSP. */
 atomic_store_explicit(&w->startup,valid?1u:2u,memory_order_release);
 if(!valid)return NULL;
 const BeamConfig *p=w->fn==plan0?&frozen_configs[0]:&frozen_configs[1];
 for(;;){
  if(atomic_load_explicit(&w->stop,memory_order_acquire))return NULL;
  unsigned phase=atomic_load_explicit(&w->phase,memory_order_acquire);
  if(phase!=SPEC_RUN){_mm_pause();if(++idle>=SPEC_IDLE_SPINS){sched_yield();idle=0;}continue;}
  idle=0;
  w->cursor=(PlanCursor){0};w->root_valid=0;
  if(atomic_load_explicit(&w->request,memory_order_acquire)==PLAN_REQUEST_CANCEL)w->result=(PlanResult){.code=PLAN_CANCEL};
  else if(valid&&predict_root(p,&w->source_root,w->source_input,w->predicted,&w->predicted_root)){
   w->root_valid=1;
   w->result=w->fn(&w->predicted_root,w->source_input+32,&w->scratch,w->want,&w->cursor,&w->request);
  }else w->result=(PlanResult){.code=-1};
  atomic_store_explicit(&w->phase,SPEC_DONE,memory_order_release);
 }
}
/* Pin only worker threads, never the caller. The caller's affinity mask
 * is the allocation contract; the first allowed CPU is reserved for it.
 * The harness supplies a mask of distinct physical cores. */
static unsigned eligible_workers(unsigned requested,int cpus[SPEC_MAX]){
#if defined(__linux__)
 cpu_set_t mask;CPU_ZERO(&mask);if(sched_getaffinity(0,sizeof mask,&mask))return 0;
 unsigned found=0;int first=1;for(int c=0;c<CPU_SETSIZE&&found<requested;c++)if(CPU_ISSET(c,&mask)){if(first){first=0;continue;}cpus[found++]=c;}
 return found;
#else
 (void)cpus;return requested;
#endif
}
static int start_worker(pthread_t *thread,SpecWorker *worker,int cpu){
#if defined(__linux__)
 pthread_attr_t attr;int rc=pthread_attr_init(&attr);if(rc)return rc;
 cpu_set_t mask;CPU_ZERO(&mask);CPU_SET(cpu,&mask);rc=pthread_attr_setaffinity_np(&attr,sizeof mask,&mask);
 if(!rc)rc=pthread_create(thread,&attr,spec_worker_main,worker);
 pthread_attr_destroy(&attr);return rc;
#else
 (void)cpu;return pthread_create(thread,NULL,spec_worker_main,worker);
#endif
}
static int speculative_frozen(const BeamConfig *p,PlanFn fn,BeamState *s,const double *in,size_t available,size_t commit,int8_t *out,size_t *done,unsigned requested){
 RESET_STATS();int cpus[SPEC_MAX]={0};requested=eligible_workers(requested,cpus);if(!requested)return beam12_r9_gather_process(p,s,in,available,commit,out,done);
 /* A caller cancellation must never leave a worker referencing its input
  * or stack. Defer cancellation for this bounded synchronous call and
  * restore the caller's original cancellation state after every join. */
 int cancel_state;if(pthread_setcancelstate(PTHREAD_CANCEL_DISABLE,&cancel_state))return beam12_r9_gather_process(p,s,in,available,commit,out,done);
 SpecWorker *w=aligned_alloc(_Alignof(SpecWorker),sizeof(SpecWorker)*requested);
 if(!w){int rc=beam12_r9_gather_process(p,s,in,available,commit,out,done);pthread_setcancelstate(cancel_state,NULL);return rc;}
 memset(w,0,sizeof(SpecWorker)*requested);pthread_t threads[SPEC_MAX];unsigned nw=0;
 for(unsigned attempt=0;attempt<requested;attempt++){
  unsigned startup;
  atomic_init(&w[nw].phase,SPEC_IDLE);atomic_init(&w[nw].stop,0);atomic_init(&w[nw].request,PLAN_CONTINUE);
  atomic_init(&w[nw].startup,0);w[nw].fn=fn;
  if(start_worker(&threads[nw],&w[nw],cpus[attempt]))break;
  while(!(startup=atomic_load_explicit(&w[nw].startup,memory_order_acquire)))sched_yield();
  if(startup!=1u){pthread_join(threads[nw],NULL);continue;}
  ++nw;
 }
 extern _Thread_local unsigned beam12_actual_workers;
 beam12_actual_workers=nw;
 STAT(0,nw);
 if(!nw){free(w);int rc=beam12_r9_gather_process(p,s,in,available,commit,out,done);pthread_setcancelstate(cancel_state,NULL);return rc;}
 PlanScratch scratch={0};PlanResult prev={0};int rc=0;
 while(*done<commit){
  const size_t start=*done;PlanRoot root=root_from(s);unsigned launched=0;
  /* A worker with a late stale job is left alone until it publishes DONE.
   * Job identity is the absolute input offset and exact predicted root. */
  if(prev.np&&commit-start>32){
   unsigned pi=0;
   for(unsigned i=0;i<nw&&pi<prev.np;i++){
    if(atomic_load_explicit(&w[i].phase,memory_order_acquire)==SPEC_RUN){STAT(7,1);continue;}
    w[i].source_root=root;w[i].source_input=in+start;w[i].offset=start+32;w[i].predicted=prev.pred[pi++];w[i].want=nw;
    atomic_store_explicit(&w[i].request,PLAN_CONTINUE,memory_order_relaxed);
    atomic_store_explicit(&w[i].phase,SPEC_RUN,memory_order_release);launched|=1u<<i;STAT(1,1);
   }
  }
  unsigned want=commit-start>32?nw:0;
  PlanCursor cursor={0};PlanResult a=fn(&root,in+start,&scratch,want,&cursor,NULL);STAT(2,1);
  rc=commit_result(p,s,in,commit,out,done,a);if(rc)break;
  prev=a;
  int matched=-1;
  /* Revoke work on wrong roots as soon as the authoritative prefix is known.
   * No scratch is reclaimed before DONE, and worker-private state is never
   * consumed for a mismatched prediction. */
  for(unsigned i=0;i<nw;i++)if(launched&(1u<<i)){
   if(!a.code&&*done-start==32&&*done<commit&&w[i].offset==*done&&w[i].source_input==in+start&&w[i].predicted==(uint32_t)a.bits&&same_root(&root,&w[i].source_root))matched=(int)i;
   else {atomic_store_explicit(&w[i].request,PLAN_REQUEST_CANCEL,memory_order_release);STAT(3,1);HSTAT(0,1);}
  }
  if(a.code||*done-start!=32){prev.np=0;continue;}
  if(matched>=0){
   unsigned i=(unsigned)matched;PlanRoot actual=root_from(s);STAT(4,1);
   unsigned phase=atomic_load_explicit(&w[i].phase,memory_order_acquire);
   if(phase!=SPEC_DONE){
    HSTAT(1,1);atomic_store_explicit(&w[i].request,PLAN_REQUEST_YIELD,memory_order_release);
    for(unsigned spin=0;phase!=SPEC_DONE&&spin<SPEC_WAIT_SPINS;spin++){_mm_pause();phase=atomic_load_explicit(&w[i].phase,memory_order_acquire);}
   }
   if(phase!=SPEC_DONE){STAT(5,1);HSTAT(2,1);atomic_store_explicit(&w[i].request,PLAN_REQUEST_CANCEL,memory_order_release);continue;}
   PlanResult b=w[i].result;
   if(!w[i].root_valid||!same_root(&actual,&w[i].predicted_root)){STAT(8,1);atomic_store_explicit(&w[i].phase,SPEC_IDLE,memory_order_release);continue;}
   if(b.code==PLAN_YIELD){
    /* The worker owns no scratch after DONE. Resume the identical pure
     * layer loop at its completed selection with the verified actual root.
     * Do not expose this internal result to commit_result. */
    HSTAT(3,1);HSTAT(4,w[i].cursor.depth);
    b=fn(&actual,in+*done,&w[i].scratch,w[i].want,&w[i].cursor,NULL);
   }else HSTAT(5,1);
   atomic_store_explicit(&w[i].phase,SPEC_IDLE,memory_order_release);
   if(b.code<0){STAT(8,1);continue;}
   STAT(6,1);size_t second=*done;rc=commit_result(p,s,in,commit,out,done,b);prev=b;
   if(b.code||*done-second!=32)prev.np=0;
  }
  if(rc)break;
 }
 for(unsigned i=0;i<nw;i++){atomic_store_explicit(&w[i].request,PLAN_REQUEST_CANCEL,memory_order_release);atomic_store_explicit(&w[i].stop,1,memory_order_release);}
 for(unsigned i=0;i<nw;i++)pthread_join(threads[i],NULL);
 free(w);STAT(9,*done);pthread_setcancelstate(cancel_state,NULL);return rc;
}
