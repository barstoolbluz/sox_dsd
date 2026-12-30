#!/usr/bin/env python3
"""Admission must precede header autodetection, even for an unexpected suffix."""
import argparse, os, pathlib, subprocess, tempfile, wave
from test_layout import dff
from reference import fixtures
p=argparse.ArgumentParser()
p.add_argument('--sox',type=pathlib.Path,required=True)
a=p.parse_args()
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
    t=pathlib.Path(td)
    (t/'probe.c').write_text(src);(t/'meminfo').write_text('MemAvailable: 32768 kB\n')
    subprocess.run(['gcc','-shared','-fPIC','-o',str(t/'probe.so'),str(t/'probe.c'),'-ldl'],check=True)
    env=dict(os.environ,LD_PRELOAD=str(t/'probe.so'),TEST_MEMINFO=str(t/'meminfo'))
    bits=dff([b'SLFT',b'SRGT'],tuple(x*1024 for x in fixtures.bits(128,2)))
    errors=0
    for name in ('unknown','misnamed.wav','-'):
        path=t/name
        if name!='-':path.write_bytes(bits)
        cmd=[str(a.sox.resolve()),'-V3','--input-buffer','67108864',
             '-' if name=='-' else str(path),'-n']
        q=subprocess.run(cmd,input=bits if name=='-' else None,env=env,capture_output=True)
        s=q.stderr.decode(errors='replace')
        if q.returncode!=2 or 'DSD memory admission' not in s or 'detected file format' in s:
            print('FAIL',name,q.returncode,s[-1200:]);errors+=1
        else:print('PASS early refusal',name)
    # Same unknown suffix with adequate admission must be decoded, not refused.
    q=subprocess.run([str(a.sox.resolve()),'-D','-V0',str(t/'unknown'),str(t/'valid.wav')],env=env,capture_output=True)
    if q.returncode or not (t/'valid.wav').is_file():
        print('FAIL admitted conversion',q.returncode,q.stderr.decode());errors+=1
    else: print('PASS admitted conversion')
    # PCM-only graph must retire provisional admission after the format opens.
    pcm=t/'ordinary.wav'
    with wave.open(str(pcm),'wb') as w:
        w.setparams((1,4,44100,0,'NONE','not compressed'))
        for _ in range(40):w.writeframesraw(bytes(1024*1024))
    q=subprocess.run([str(a.sox.resolve()),'-D','-V0','--temp','/dev/shm',
        str(pcm),'-n','reverse'],env=env,capture_output=True)
    if q.returncode:
        print('FAIL ordinary PCM graph',q.returncode,q.stderr.decode());errors+=1
    else:print('PASS PCM-only graph retires provisional admission')
    raise SystemExit(bool(errors))
