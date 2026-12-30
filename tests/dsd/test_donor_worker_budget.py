#!/usr/bin/env python3
"""Observe requested-byte ownership exactly at each frozen donor allocator.
The allocator and affinity controls are test-local; no worker is started."""
import argparse,pathlib,subprocess,tempfile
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
extern void *lsx_weighted_r9_spec_create(const int *,int,int,int,int);
extern void *lsx_stagger_r9_spec_create(const int *,int,int,int,int);
extern void *lsx_avx2_fast_pool_create(const int *,unsigned);
extern int beam12_plan_process(const BeamConfig *,BeamState *,const double *,size_t,size_t,int8_t *,size_t *,unsigned);
extern int __real_posix_memalign(void **,size_t,size_t);
extern void *__real_calloc(size_t,size_t);
extern void *__real_aligned_alloc(size_t,size_t);
static int armed,seen,failures;
static uint64_t before;
static void allocation(size_t bytes){
  ++seen;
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
  armed=1;assert(!lsx_weighted_r9_spec_create(cpus,2,80,80,0));finish();
  armed=2;assert(!lsx_stagger_r9_spec_create(cpus,3,80,80,0));finish();
  armed=3;assert(!lsx_avx2_fast_pool_create(cpus,2));finish();
  {BeamState state;static double input[4096+63];static int8_t out[4096];size_t done=0;
   assert(!beam12_init(&state));
   armed=4;(void)beam12_plan_process(&frozen_configs[1],&state,input,4096+63,4096,out,&done,3);finish();}
  sox_quit();return !!failures;
}
'''
with tempfile.TemporaryDirectory() as td:
    d=pathlib.Path(td);(d/'test.c').write_text(source);b=a.build.resolve()
    subprocess.run([str(b/'libtool'),'--mode=link','gcc','-I'+str(root/'src'),
       '-I'+str(b/'src'),'-I'+str(b),'-o',str(d/'probe'),str(d/'test.c'),
       str(b/'src/libsox_ng.la'),'-fopenmp',*[f'-Wl,--wrap={n}' for n in
       ('posix_memalign','calloc','aligned_alloc','sched_getaffinity')]],cwd=b,check=True)
    q=subprocess.run([str(d/'probe')],capture_output=True,text=True)
    print(q.stdout+q.stderr,end='')
    if q.returncode==77:print('SKIP unsupported donor ISA')
    raise SystemExit(q.returncode)
