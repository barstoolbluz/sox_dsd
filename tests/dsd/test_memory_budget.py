#!/usr/bin/env python3
"""Linux admission unit test. Only this linked test can redirect kernel files."""
import os, pathlib, subprocess, sys, tempfile
P = pathlib.Path
root = P(__file__).resolve().parents[2]
M = 1024 * 1024
src = r'''
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
extern void lsx_dsd_memory_begin(void);
extern int lsx_dsd_memory_check(uint64_t);
extern int lsx_dsd_memory_claim(uint64_t);
extern void lsx_dsd_memory_release(uint64_t);
extern FILE *__real_fopen(const char *, const char *);
extern FILE *__real_fopen64(const char *, const char *);
static const char *redirect(const char *p, char *buf, size_t n)
{
    const char *r = getenv("TEST_MEMORY_ROOT");
    if (!strncmp(p,"/proc/",6)) snprintf(buf,n,"%s%s",r,p);
    else if (!strncmp(p,"/sys/fs/cgroup/",15)) snprintf(buf,n,"%s%s",r,p);
    else return p;
    return buf;
}
FILE *__wrap_fopen(const char *p,const char *m)
{char b[8192];return __real_fopen(redirect(p,b,sizeof b),m);}
FILE *__wrap_fopen64(const char *p,const char *m)
{char b[8192];return __real_fopen64(redirect(p,b,sizeof b),m);}
int main(int argc,char **argv)
{
    uint64_t request=strtoull(argv[1],0,10);
    int expected=atoi(argv[2]), actual;
    lsx_dsd_memory_begin();
    actual=lsx_dsd_memory_claim(request);
    if (actual) lsx_dsd_memory_release(request);
    if (actual!=expected) {
        fprintf(stderr,"request %llu expected %d actual %d\n",
            (unsigned long long)request,expected,actual);
        return 1;
    }
    return 0;
}
'''
cases = [
    # name, MemAvailable (MiB), child (max/current/inactive_file MiB),
    # parent, request MiB, expected
    ("small", 8192, (512, 64, 0), (None, None, None), 32, 1),
    ("cache", 8192, (4096, 3900, 3700), (None, None, None), 512, 1),
    ("missing-host", None, (512, 64, 0), (None, None, None), 32, 1),
    ("unreadable-current", 8192, (512, None, None), (None, None, None), 32, 1),
    ("unreadable-max", 512, (None, 64, 0), (None, None, None), 32, 1),
    ("ancestor", 8192, (4096, 64, 0), (512, 480, 0), 64, 0),
    ("over-budget", 8192, (512, 400, 0), (None, None, None), 128, 0),
    ("host-exhausted", 0, (512, 0, 0), (None, None, None), 1, 0),
    ("cache-clamped", 8192, (512, 64, 1024), (None, None, None), 513, 0),
    ("no-stat", 8192, (512, 480, None), (None, None, None), 64, 0),
]
with tempfile.TemporaryDirectory() as td:
    d=P(td); c=d/'test.c'; c.write_text(src); exe=d/'test'
    subprocess.run([str(root/'libtool'),'--mode=link','gcc','-o',str(exe),str(c),
        str(root/'src/libsox_ng.la'),'-fopenmp','-Wl,--wrap=fopen','-Wl,--wrap=fopen64'],check=True,cwd=root)
    failures=0
    for name, host, child, parent, request, expect in cases:
        case=d/name; proc=case/'proc'; proc.mkdir(parents=True)
        (proc/'self').mkdir(); (proc/'self/cgroup').write_text('0::/child\n')
        (proc/'meminfo').write_text('MemTotal: 8388608 kB\n'+('' if host is None else f'MemAvailable: {host*1024} kB\n'))
        cg=case/'sys/fs/cgroup'; (cg/'child').mkdir(parents=True)
        for path, (limit, used, cache) in ((cg/'child',child),(cg,parent)):
            for file,value in (('memory.max',limit),('memory.current',used)):
                if value is not None:(path/file).write_text(f'{value*M}\n')
            if cache is not None:(path/'memory.stat').write_text(f'anon 0\ninactive_file {cache*M}\n')
        q=subprocess.run([str(exe),str(request*M),str(expect)],env=dict(os.environ,TEST_MEMORY_ROOT=str(case)),capture_output=True,text=True)
        print(name, 'PASS' if not q.returncode else 'FAIL',q.stderr.strip())
        failures+=bool(q.returncode)
    sys.exit(bool(failures))
