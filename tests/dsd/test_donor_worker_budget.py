#!/usr/bin/env python3
"""Observe requested-byte ownership exactly at each frozen donor allocator.
Allocator failure injection and affinity controls are test-local; lifecycle workers run unpinned."""
import argparse,os,pathlib,subprocess,tempfile
p=argparse.ArgumentParser();p.add_argument('--build',type=pathlib.Path,required=True);a=p.parse_args()
root=pathlib.Path(__file__).resolve().parents[2]
source=r'''
#define _GNU_SOURCE
#include "sox_i.h"
#include "sdm12/predictive/beam12.h"
#include "sdm12/r7/frozen.h"
#include <assert.h>
#include <sched.h>
#include <errno.h>
#include <pthread.h>
#include <string.h>
extern void *lsx_weighted_r9_spec_create(const int *,int,int,int,int);
extern void *lsx_stagger_r9_spec_create(const int *,int,int,int,int);
extern void *lsx_avx2_fast_pool_create(const int *,unsigned);
extern void lsx_weighted_r9_spec_destroy(void *);
extern void lsx_stagger_r9_spec_destroy(void *);
extern void lsx_avx2_fast_pool_destroy(void *);
extern int beam12_plan_process(const BeamConfig *,BeamState *,const double *,size_t,size_t,int8_t *,size_t *,unsigned);
extern int __real_posix_memalign(void **,size_t,size_t);
extern void *__real_calloc(size_t,size_t);
extern void *__real_aligned_alloc(size_t,size_t);
extern FILE *__real_fopen(const char *,const char *);
extern FILE *__real_fopen64(const char *,const char *);
static const char *redirect(const char *p){
  if(getenv("TEST_MEMINFO")){
    if(!strcmp(p,"/proc/meminfo"))return getenv("TEST_MEMINFO");
    if(!strcmp(p,"/proc/self/cgroup"))return "/dev/null";
  }
  return p;
}
FILE *__wrap_fopen(const char *p,const char *m){return __real_fopen(redirect(p),m);}
FILE *__wrap_fopen64(const char *p,const char *m){return __real_fopen64(redirect(p),m);}
static int armed,seen,failures;
static uint64_t before;
static size_t sizes[5];
static void allocation(size_t bytes){
  ++seen;sizes[armed]=bytes;
  if(lsx_dsd_memory_used()!=before+bytes){
    fprintf(stderr,"allocator %d requested %zu, charged %llu\n",armed,bytes,
      (unsigned long long)(lsx_dsd_memory_used()-before));++failures;
  }
}
int __wrap_posix_memalign(void **out,size_t align,size_t bytes){
  if(armed==1||armed==2){allocation(bytes);return ENOMEM;}
  return __real_posix_memalign(out,align,bytes);
}
void *__wrap_calloc(size_t n,size_t bytes){
  if(armed==3){allocation(n*bytes);return NULL;}
  return __real_calloc(n,bytes);
}
void *__wrap_aligned_alloc(size_t align,size_t bytes){
  if(armed==4){allocation(bytes);return NULL;}
  return __real_aligned_alloc(align,bytes);
}
int __wrap_sched_getaffinity(pid_t pid,size_t n,cpu_set_t *mask){
  (void)pid;(void)n;CPU_ZERO(mask);
  for(int i=0;i<4;i++)CPU_SET(i,mask);
  return 0;
}
/* Real thread lifecycle without pinning a host CPU. */
int __wrap_pthread_setaffinity_np(pthread_t t,size_t n,const cpu_set_t *m)
{(void)t;(void)n;(void)m;return 0;}
int __wrap_pthread_attr_setaffinity_np(pthread_attr_t *t,size_t n,const cpu_set_t *m)
{(void)t;(void)n;(void)m;return 0;}
static void finish(void){
  if(!seen||lsx_dsd_memory_used()!=before){fprintf(stderr,"route %d missing allocation or leaked charge\n",armed);++failures;}
  armed=seen=0;
}
int main(void){
  int cpus[]={0,1,2,3};
  if(!__builtin_cpu_supports("avx512f")||!__builtin_cpu_supports("avx512dq")||
     !__builtin_cpu_supports("avx512vl")||!__builtin_cpu_supports("avx512vpopcntdq")||
     !__builtin_cpu_supports("avx2")||!__builtin_cpu_supports("fma")||
     !__builtin_cpu_supports("bmi2")) return 77;
  assert(sox_init()==SOX_SUCCESS);
  before=lsx_dsd_memory_used();
  if(getenv("TEST_MEMINFO")){
    BeamState state; static double input[4096+63];static int8_t out[4096];size_t done=1;
    lsx_dsd_memory_begin();
    armed=1;assert(!lsx_weighted_r9_spec_create(cpus,2,80,80,0));assert(!seen);
    armed=2;assert(!lsx_stagger_r9_spec_create(cpus,3,80,80,0));assert(!seen);
    armed=3;assert(!lsx_avx2_fast_pool_create(cpus,2));assert(!seen);
    armed=4;assert(!beam12_init(&state));
    assert(beam12_plan_process(&frozen_configs[1],&state,input,4096+63,4096,out,&done,3)==BEAM_STATE);
    assert(!seen && !done && lsx_dsd_memory_used()==before);
    sox_quit();return 0;
  }
  armed=1;assert(!lsx_weighted_r9_spec_create(cpus,2,80,80,0));finish();
  armed=2;assert(!lsx_stagger_r9_spec_create(cpus,3,80,80,0));finish();
  armed=3;assert(!lsx_avx2_fast_pool_create(cpus,2));finish();
  {BeamState state;static double input[4096+63];static int8_t out[4096];size_t done=0;
   assert(!beam12_init(&state));
   armed=4;(void)beam12_plan_process(&frozen_configs[1],&state,input,4096+63,4096,out,&done,3);finish();}
  {
    void *p;
    p=lsx_weighted_r9_spec_create(cpus,2,80,80,0);
    assert(p && lsx_dsd_memory_used()==before+sizes[1]);
    lsx_weighted_r9_spec_destroy(p);assert(lsx_dsd_memory_used()==before);
    p=lsx_stagger_r9_spec_create(cpus,3,80,80,0);
    assert(p && lsx_dsd_memory_used()==before+sizes[2]);
    lsx_stagger_r9_spec_destroy(p);assert(lsx_dsd_memory_used()==before);
    p=lsx_avx2_fast_pool_create(cpus,2);
    assert(p && lsx_dsd_memory_used()==before+sizes[3]);
    lsx_avx2_fast_pool_destroy(p);assert(lsx_dsd_memory_used()==before);
  }
  {
    BeamState a,b; static double input[4096+63]; static int8_t x[4096],y[4096];
    size_t nx=0,ny=0;
    assert(!beam12_init(&a));b=a;
    assert(!beam12_plan_process(&frozen_configs[1],&a,input,4096+63,4096,x,&nx,3));
    assert(lsx_dsd_memory_used()==before);
    assert(!beam12_plan_process(&frozen_configs[1],&b,input,4096+63,4096,y,&ny,0));
    assert(nx==4096 && ny==nx && !memcmp(x,y,nx));
    assert(lsx_dsd_memory_used()==before);
  }
  sox_quit();return !!failures;
}
'''
with tempfile.TemporaryDirectory() as td:
    d=pathlib.Path(td);(d/'test.c').write_text(source);b=a.build.resolve()
    subprocess.run([str(b/'libtool'),'--mode=link','gcc','-I'+str(root/'src'),
       '-I'+str(b/'src'),'-I'+str(b),'-o',str(d/'probe'),str(d/'test.c'),
       str(b/'src/libsox_ng.la'),'-fopenmp',*[f'-Wl,--wrap={n}' for n in
       ('posix_memalign','calloc','aligned_alloc','sched_getaffinity','pthread_setaffinity_np','pthread_attr_setaffinity_np','fopen','fopen64')]],cwd=b,check=True)
    q=subprocess.run([str(d/'probe')],capture_output=True,text=True)
    print(q.stdout+q.stderr,end='')
    if q.returncode==0:
        print("PASS four allocation failures, persistent pool lifetime, synchronous R16 lifetime and output bytes")
        (d/'meminfo').write_text('MemAvailable: 0 kB\n')
        q=subprocess.run([str(d/'probe')],env=dict(os.environ,TEST_MEMINFO=str(d/'meminfo')),text=True,capture_output=True)
        print(q.stdout+q.stderr,end='')
        if not q.returncode:print("PASS all four budget refusals before donor allocation")
    if q.returncode==77:print('SKIP unsupported donor ISA')
    raise SystemExit(q.returncode)
