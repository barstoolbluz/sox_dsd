#!/usr/bin/env python3
"""Exercise the real codec handlers, not format-object allocation accounting."""
import argparse, os, pathlib, subprocess, tempfile
from test_layout import dff
from reference import fixtures
p=argparse.ArgumentParser()
p.add_argument('--sox',type=pathlib.Path,required=True)
a=p.parse_args()
sox=str(a.sox.resolve())
src=r'''
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
static FILE *redirect(const char *p,const char *m,int wide)
{
  if (!strcmp(p,"/proc/meminfo")) p=getenv("TEST_MEMINFO");
  else if (!strcmp(p,"/proc/self/cgroup")) p="/dev/null";
  FILE *(*f)(const char*,const char*)=dlsym(RTLD_NEXT,wide?"fopen64":"fopen");
  return f(p,m);
}
FILE *fopen(const char *p,const char *m){return redirect(p,m,0);}
FILE *fopen64(const char *p,const char *m){return redirect(p,m,1);}
int fallocate(int fd,int mode,off_t offset,off_t size)
{
  if (getenv("TEST_CODEC_NOSPACE")) {errno=ENOSPC;return -1;}
  int (*f)(int,int,off_t,off_t)=dlsym(RTLD_NEXT,"fallocate");
  return f(fd,mode,offset,size);
}
int fallocate64(int fd,int mode,off64_t offset,off64_t size)
{
  if (getenv("TEST_CODEC_NOSPACE")) {errno=ENOSPC;return -1;}
  int (*f)(int,int,off64_t,off64_t)=dlsym(RTLD_NEXT,"fallocate64");
  return f(fd,mode,offset,size);
}
'''
with tempfile.TemporaryDirectory() as td:
    t=pathlib.Path(td)
    (t/'probe.c').write_text(src)
    (t/'low').write_text('MemAvailable: 32768 kB\n')
    (t/'high').write_text('MemAvailable: 2097152 kB\n')
    subprocess.run(['gcc','-shared','-fPIC','-o',str(t/'probe.so'),str(t/'probe.c'),'-ldl'],check=True)
    env=dict(os.environ,LD_PRELOAD=str(t/'probe.so'),TEST_MEMINFO=str(t/'high'))
    original=t/'in.dff'
    original.write_bytes(dff([b'SLFT',b'SRGT'], fixtures.bits(131072,2)))
    errors=0
    for codec in ('w64','flac','ogg','wv'):
        help_=subprocess.run([sox,'--help-format',codec],capture_output=True)
        if b'Format:' not in help_.stdout:
            if codec=='w64': print('FAIL mandatory W64 unavailable');errors+=1
            else: print('SKIP unavailable',codec)
            continue
        good=t/('good.'+codec); bad=t/('bad.'+codec)
        opts=['-b','16'] if codec!='ogg' else []
        command=[sox,'-D',str(original),*opts]
        q=subprocess.run([*command,str(good)],env=env,capture_output=True)
        if q.returncode:
            print('FAIL admitted',codec,q.stderr.decode());errors+=1;continue
        for case,change in [('instance',{'TEST_MEMINFO':str(t/'low')}),
                            ('reserve',{'TEST_CODEC_NOSPACE':'1'})]:
            q=subprocess.run([*command,str(bad)],env=dict(env,**change),capture_output=True)
            want=b'codec instance' if case=='instance' else b'codec output reservation'
            if q.returncode!=2 or want not in q.stderr or bad.exists():
                print('FAIL',codec,case,q.returncode,bad.exists(),q.stderr.decode());errors+=1
                bad.unlink(missing_ok=True)
            else: print('PASS',codec,case)
        if codec=='flac':
            # Failed handler start never owns an existing pathname or a link.
            existing=t/'existing.flac'; existing.write_bytes(b'')
            link=t/'link.flac'; link.symlink_to(existing)
            for path in (existing,link):
                q=subprocess.run([*command,'-C','99',str(path)],env=env,capture_output=True)
                if q.returncode!=2 or not existing.is_file() or not link.is_symlink():
                    print('FAIL codec start ownership',path.name);errors+=1
                    existing.touch(exist_ok=True)
                else: print('PASS codec start ownership',path.name)
        q=subprocess.run([sox,'-D',str(good),'-r','dsd64',str(t/'bad.dsf')],
                         env=dict(env,TEST_MEMINFO=str(t/'low')),capture_output=True)
        if q.returncode!=2 or b'codec instance' not in q.stderr or (t/'bad.dsf').exists():
            print('FAIL',codec,'read instance',q.returncode,q.stderr.decode());errors+=1
            (t/'bad.dsf').unlink(missing_ok=True)
        else: print('PASS',codec,'read instance')
    raise SystemExit(bool(errors))
