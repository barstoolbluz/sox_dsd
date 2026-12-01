/* Linux target-host diagnostic. Wrap real pthread lifecycle functions in
 * the static native adapter. No instrumentation in the frozen R16 sources.
 * The idle control reproduces the scheduler's pinned start/join lifecycle
 * without planning or worker scratch; real join time includes remaining work.
 */
#define _GNU_SOURCE
#include "dsd_sdm12.h"
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdint.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <errno.h>

static uint64_t startup_ns, join_ns, creates, joins;
static atomic_int stop;
static uint64_t now(void)
{
  struct timespec t;
  if (clock_gettime(CLOCK_MONOTONIC,&t)) {perror("clock_gettime");exit(1);}
  return (uint64_t)t.tv_sec*1000000000u+(uint64_t)t.tv_nsec;
}
extern int __real_pthread_create(pthread_t *,const pthread_attr_t *,void *(*)(void *),void *);
extern int __real_pthread_join(pthread_t,void **);
extern int __real_pthread_attr_init(pthread_attr_t *);
extern int __real_pthread_attr_setaffinity_np(pthread_attr_t *,size_t,const cpu_set_t *);
extern int __real_pthread_attr_destroy(pthread_attr_t *);
int __wrap_pthread_create(pthread_t *t,const pthread_attr_t *a,void *(*f)(void *),void *p)
{uint64_t n=now();int rc=__real_pthread_create(t,a,f,p);startup_ns+=now()-n;if(!rc)++creates;return rc;}
int __wrap_pthread_join(pthread_t t,void **p)
{uint64_t n=now();int rc=__real_pthread_join(t,p);join_ns+=now()-n;if(!rc)++joins;return rc;}
int __wrap_pthread_attr_init(pthread_attr_t *a)
{uint64_t n=now();int rc=__real_pthread_attr_init(a);startup_ns+=now()-n;return rc;}
int __wrap_pthread_attr_setaffinity_np(pthread_attr_t *a,size_t n,const cpu_set_t *p)
{uint64_t start=now();int rc=__real_pthread_attr_setaffinity_np(a,n,p);startup_ns+=now()-start;return rc;}
int __wrap_pthread_attr_destroy(pthread_attr_t *a)
{uint64_t n=now();int rc=__real_pthread_attr_destroy(a);startup_ns+=now()-n;return rc;}
static void *idle(void *unused)
{
  (void)unused;
  while(!atomic_load_explicit(&stop,memory_order_acquire)) {
#if defined(__x86_64__) || defined(__i386__)
    __asm__ __volatile__("pause" ::: "memory");
#endif
  }
  return NULL;
}
static int idle_block(unsigned workers,const int *cpus)
{
  pthread_t threads[3];unsigned n=0,i;int failed=0;
  atomic_store_explicit(&stop,0,memory_order_relaxed);
  while(n<workers) {
    pthread_attr_t attr;cpu_set_t mask;int rc;
    rc=pthread_attr_init(&attr);if(rc){failed=1;break;}
    CPU_ZERO(&mask);CPU_SET(cpus[n+1],&mask);
    rc=pthread_attr_setaffinity_np(&attr,sizeof(mask),&mask);
    if(!rc)rc=pthread_create(&threads[n],&attr,idle,NULL);
    pthread_attr_destroy(&attr);
    if(rc){failed=1;break;}++n;
  }
  atomic_store_explicit(&stop,1,memory_order_release);
  for(i=0;i<n;++i)if(pthread_join(threads[i],NULL))failed=1;
  return failed;
}
int main(int argc,char **argv)
{
  static double input[LSX_SDM12_BLOCK+LSX_SDM12_LOOKAHEAD];
  static int8_t output[LSX_SDM12_BLOCK];
  lsx_sdm12_stream *p=NULL;uint64_t start,wall,calls=0;
  unsigned w,blocks,i,lo=0,hi=0,ncpu=0;int cpus[4],c,control,rc=1;cpu_set_t mask;
  char *end;unsigned long v;
  if(argc!=4 || (strcmp(argv[1],"actual") && strcmp(argv[1],"idle")))goto usage;
  control=!strcmp(argv[1],"idle");
  errno=0;v=strtoul(argv[2],&end,10);if(errno||end==argv[2]||*end||v>3)goto usage;w=(unsigned)v;
  errno=0;v=strtoul(argv[3],&end,10);if(errno||end==argv[3]||*end||!v||v>1000000)goto usage;blocks=(unsigned)v;
  if(sched_getaffinity(0,sizeof(mask),&mask))return 1;
  {
    cpu_set_t seen;CPU_ZERO(&seen);
    for(c=0;c<CPU_SETSIZE;++c)if(CPU_ISSET(c,&mask)) {
      char path[128];FILE *f;int core,parsed;
      snprintf(path,sizeof(path),"/sys/devices/system/cpu/cpu%d/topology/thread_siblings_list",c);
      f=fopen(path,"r");
      if(!f){fprintf(stderr,"cannot read physical-core topology for CPU %d\n",c);return 2;}
      parsed=fscanf(f,"%d",&core);fclose(f);
      if(parsed!=1||core<0||core>=CPU_SETSIZE){fprintf(stderr,"invalid physical-core topology for CPU %d\n",c);return 2;}
      if(CPU_ISSET(core,&seen)){fprintf(stderr,"affinity includes SMT siblings (CPU %d)\n",c);return 2;}
      CPU_SET(core,&seen);
      if(ncpu<4)cpus[ncpu++]=c;
    }
  }
  if(ncpu<w+1){fprintf(stderr,"provide at least workers+1 distinct physical cores\n");return 2;}
  if(!control && lsx_sdm12_stream_create(LSX_SDM12_CONTROLLER,w,0,1,0,&p))goto done;
  start=now();
  for(i=0;i<blocks;++i) {
    if(control){if(idle_block(w,cpus))goto done;}
    else {
      size_t n=LSX_SDM12_BLOCK+(i==0?LSX_SDM12_LOOKAHEAD:0),want=n;
      if(lsx_sdm12_stream_push(p,input,&n)||n!=want)goto done;
      n=LSX_SDM12_BLOCK;
      if(lsx_sdm12_stream_read(p,output,&n)||n!=LSX_SDM12_BLOCK)goto done;
    }
  }
  wall=now()-start;
  if(control){calls=blocks;lo=hi=w;}
  else lsx_sdm12_stream_workers(p,&lo,&hi,&calls);
  printf("{\"mode\":\"%s\",\"workers_requested\":%u,\"workers_min\":%u,\"workers_max\":%u,\"blocks\":%u,\"eligible_calls\":%" PRIu64 ",\"creates\":%" PRIu64 ",\"joins\":%" PRIu64 ",\"wall_ns\":%" PRIu64 ",\"startup_ns\":%" PRIu64 ",\"join_ns\":%" PRIu64 ",\"startup_ns_per_block\":%.3f,\"join_ns_per_block\":%.3f,\"backend\":\"%s\"}\n",
      argv[1],w,lo,hi,blocks,calls,creates,joins,wall,startup_ns,join_ns,(double)startup_ns/blocks,(double)join_ns/blocks,control?"idle-control":lsx_sdm12_stream_backend(p));
  rc=(calls==blocks&&lo==w&&hi==w&&creates==(uint64_t)blocks*w&&joins==creates&&
      (control||!strcmp(lsx_sdm12_stream_backend(p),"avx512-r16-full")))?0:2;
done:
  lsx_sdm12_stream_destroy(p);return rc;
usage:
  fprintf(stderr,"usage: %s actual|idle workers(0-3) blocks\n",argv[0]);return 2;
}
