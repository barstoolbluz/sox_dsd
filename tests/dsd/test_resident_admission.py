#!/usr/bin/env python3
"""W10-13: a constrained high-rate job refuses before creating output.
Run --systemd on a cgroup-v2 owner host; default mode replaces only the
kernel budget files and exercises the actual CLI admission path."""
import argparse, os, pathlib, subprocess, tempfile
from test_layout import dff
from reference import fixtures
p=argparse.ArgumentParser()
p.add_argument('--sox',type=pathlib.Path,required=True)
p.add_argument('--systemd',action='store_true')
a=p.parse_args()
sox=str(a.sox.resolve())
src=r'''
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dlfcn.h>
static FILE *redirect(const char *p,const char *m,int wide)
{
  if (!strcmp(p,"/proc/meminfo")) p=getenv("TEST_MEMINFO");
  else if (!strcmp(p,"/proc/self/cgroup")) p="/dev/null";
  FILE *(*f)(const char*,const char*)=dlsym(RTLD_NEXT,wide?"fopen64":"fopen");
  return f(p,m);
}
FILE *fopen(const char *p,const char *m){return redirect(p,m,0);}
FILE *fopen64(const char *p,const char *m){return redirect(p,m,1);}
'''
with tempfile.TemporaryDirectory() as td:
    t=pathlib.Path(td); original=t/'in.dff'; out=t/'out.dsf'
    original.write_bytes(dff([b'SLFT',b'SRGT'],fixtures.bits(131072,2)))
    env=dict(os.environ,OMP_NUM_THREADS='1')
    cmd=[sox,'-D','--precision','64',str(original),'-r','dsd1024',str(out)]
    if a.systemd:
        cmd=['systemd-run','--user','--wait','--pipe','--collect',
             '-p','MemoryMax=20M','-p','MemorySwapMax=0',*cmd]
    else:
        (t/'probe.c').write_text(src)
        (t/'low').write_text('MemAvailable: 20480 kB\n')
        subprocess.run(['gcc','-shared','-fPIC','-o',str(t/'probe.so'),str(t/'probe.c'),'-ldl'],check=True)
        env.update(LD_PRELOAD=str(t/'probe.so'),TEST_MEMINFO=str(t/'low'))
    q=subprocess.run(cmd,env=env,capture_output=True,text=True)
    print(q.stderr,end='')
    if q.returncode!=2 or out.exists() or 'resident admission' not in q.stderr:
        print('FAIL resident admission',q.returncode,out.exists())
        raise SystemExit(1)
    print('PASS resident admission: clean refusal before output creation')

    if not a.systemd:
        # Zero speculative workers is supported; it must not underflow
        # the resident allowance and reject an otherwise admitted job.
        import wave
        pcm=t/'one.wav'; encoded=t/'one.dsf'
        with wave.open(str(pcm),'wb') as w:
            w.setparams((1,2,88200,16,'NONE','not compressed'))
            w.writeframes(b'\0'*32)
        (t/'high').write_text('MemAvailable: 2097152 kB\n')
        q=subprocess.run([sox,'-D','--precision','64','--encode','sdm12','--sdm12-workers','0',
                          str(pcm),'-r','dsd64',str(encoded)],
                         env=dict(env,TEST_MEMINFO=str(t/'high')),capture_output=True,text=True)
        assert q.returncode==0 and encoded.exists(),q.stderr
        print('PASS zero speculative workers')
