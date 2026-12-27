/* Observe the actual CLI effect scheduler, real OpenMP team and real pthread
 * controller calls. Optional topology fixture substitutes absent sysfs only. */
#define _GNU_SOURCE
#include "sox_i.h"
#include "pcmdsd.h"
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <unistd.h>
static atomic_uint team_max,workers_live,workers_max,total_max,starts,joins,flow_calls;
static void maximum(atomic_uint *p,unsigned n)
{
  unsigned old=atomic_load(p);
  while(old<n && !atomic_compare_exchange_weak(p,&old,n)) {}
}
FILE *__real_fopen(const char *,const char *);
FILE *__wrap_fopen(const char *path,const char *mode)
{
  unsigned cpu;int end=0;
  if(!getenv("SOX_P58_REAL_TOPOLOGY") &&
      sscanf(path,"/sys/devices/system/cpu/cpu%u/topology/thread_siblings_list%n",&cpu,&end)==1 &&
      end>0 && !path[end]) {
    FILE *f=tmpfile();if(!f)abort();fprintf(f,"%u\n",cpu);rewind(f);return f;
  }
  return __real_fopen(path,mode);
}
int __real_pthread_create(pthread_t *,const pthread_attr_t *,void *(*)(void *),void *);
int __wrap_pthread_create(pthread_t *t,const pthread_attr_t *a,void *(*fn)(void *),void *arg)
{
  int rc=__real_pthread_create(t,a,fn,arg);
  if(!rc) {
    unsigned live=atomic_fetch_add(&workers_live,1)+1;
    atomic_fetch_add(&starts,1);maximum(&workers_max,live);
    maximum(&total_max,live+(unsigned)omp_get_num_threads());
  }
  return rc;
}
int __real_pthread_join(pthread_t *,void **);
int __wrap_pthread_join(pthread_t t,void **ret)
{
  int rc=__real_pthread_join(t,ret);
  if(!rc){atomic_fetch_sub(&workers_live,1);atomic_fetch_add(&joins,1);}
  return rc;
}
int __real_lsx_pcmdsd_flow(sox_effect_t *,const sox_sample_t *,sox_sample_t *,size_t *,size_t *);
int __wrap_lsx_pcmdsd_flow(sox_effect_t *e,const sox_sample_t *in,sox_sample_t *out,size_t *ni,size_t *no)
{
  unsigned team=(unsigned)omp_get_num_threads();
  atomic_fetch_add(&flow_calls,1);maximum(&team_max,team);
  maximum(&total_max,team+atomic_load(&workers_live));
  int rc=__real_lsx_pcmdsd_flow(e,in,out,ni,no);
  maximum(&total_max,team+atomic_load(&workers_live));
  return rc;
}
__attribute__((destructor)) static void report(void)
{
  fprintf(stderr,"P58 team=%u worker_peak=%u combined=%u created=%u joined=%u live=%u flow_calls=%u\n",
      atomic_load(&team_max),atomic_load(&workers_max),atomic_load(&total_max),
      atomic_load(&starts),atomic_load(&joins),atomic_load(&workers_live),atomic_load(&flow_calls));
}
