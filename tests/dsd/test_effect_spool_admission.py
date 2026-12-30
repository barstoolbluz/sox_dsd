#!/usr/bin/env python3
"""Known graph spool extent must be admitted before any sample is processed."""
import argparse, os, pathlib, subprocess, tempfile
p=argparse.ArgumentParser()
p.add_argument('--build',type=pathlib.Path,required=True)
a=p.parse_args()
root=pathlib.Path(__file__).resolve().parents[2]
source=r'''
#include "sox_i.h"
#include <assert.h>
#include <string.h>
extern FILE *__real_fopen(const char *, const char *);
extern FILE *__real_fopen64(const char *, const char *);
static FILE *redirect(const char *p,const char *m,int wide)
{
  if (!strcmp(p,"/proc/meminfo")) p=getenv("TEST_MEMINFO");
  else if (!strcmp(p,"/proc/self/cgroup")) p="/dev/null";
  return wide?__real_fopen64(p,m):__real_fopen(p,m);
}
FILE *__wrap_fopen(const char *p,const char *m){return redirect(p,m,0);}
FILE *__wrap_fopen64(const char *p,const char *m){return redirect(p,m,1);}
int main(int argc,char **argv)
{
  const char *names[]={"gain","repeat","reverse"};
  unsigned failures=0;
  assert(sox_init()==SOX_SUCCESS);
  sox_globals.tmp_path="/dev/shm";
  lsx_dsd_memory_begin();
  for(unsigned i=0;i<3;++i){
    for(unsigned test=0;test<3;++test){
      sox_effect_t *e=sox_create_effect(sox_find_effect(names[i]));
      char *opts[]={"-n"};
      uint64_t before=lsx_dsd_memory_used();
      int r;
      if(i==0) assert(sox_effect_options(e,1,opts)==SOX_SUCCESS);
      else assert(sox_effect_options(e,0,NULL)==SOX_SUCCESS);
      e->global_info=sox_get_effects_globals();
      e->in_signal.channels=2;e->in_signal.rate=44100;
      e->in_signal.length=test==0?1048576*8:test==1?8192:SOX_UNKNOWN_LEN;
      e->flows=i==0?1:2;
      e->out_signal=e->in_signal;
      r=e->handler.start(e);
      if(test==0){
        if(r==SOX_SUCCESS){fprintf(stderr,"%s accepted oversized extent\n",names[i]);++failures;}
      } else {
        if(r!=SOX_SUCCESS || lsx_dsd_memory_used()<=before ||
          (test==1 && lsx_dsd_memory_used()-before < (i==0?32768:16384))){
          fprintf(stderr,"%s no pre-start charge test %u\n",names[i],test);++failures;
        }
      }
      if(r==SOX_SUCCESS) assert(e->handler.stop(e)==SOX_SUCCESS);
      if(lsx_dsd_memory_used()!=before){fprintf(stderr,"%s leaked ledger bytes\n",names[i]);++failures;}
      e->flows=0;sox_delete_effect(e);
    }
  }
  sox_quit();
  return !!failures;
}
'''
with tempfile.TemporaryDirectory() as td:
    d=pathlib.Path(td);(d/'test.c').write_text(source)
    (d/'meminfo').write_text('MemAvailable: 4096 kB\n')
    b=a.build.resolve()
    subprocess.run([str(b/'libtool'),'--mode=link','gcc','-I'+str(root/'src'),
        '-I'+str(b/'src'),'-I'+str(b),'-o',str(d/'probe'),str(d/'test.c'),
        str(b/'src/libsox_ng.la'),'-fopenmp','-Wl,--wrap=fopen','-Wl,--wrap=fopen64'],check=True,cwd=b)
    q=subprocess.run([str(d/'probe')],env=dict(os.environ,TEST_MEMINFO=str(d/'meminfo')),text=True,capture_output=True)
    print(q.stdout+q.stderr,end='')
    raise SystemExit(q.returncode)
