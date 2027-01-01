#!/usr/bin/env python3
"""Owner W10 sweep: actual child peak RSS, native command and byte identity.
--systemd additionally checks the physical unit peak and oom_kill counter."""
import argparse, ctypes, hashlib, os, pathlib, struct, subprocess, tempfile
PRELOAD=r'''
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dlfcn.h>
static FILE *redirect(const char *p,const char *m,int wide) {
  if (!strcmp(p,"/proc/meminfo")) p=getenv("TEST_MEMINFO");
  FILE *(*f)(const char*,const char*)=dlsym(RTLD_NEXT,wide?"fopen64":"fopen");
  if (!strcmp(p,"/proc/self/cgroup")) p=getenv("TEST_CGROUP");
  else if (!strcmp(p,"/sys/fs/cgroup/sox-resident-test/memory.max")) p=getenv("TEST_MAX");
  else if (!strcmp(p,"/sys/fs/cgroup/sox-resident-test/memory.stat")) p=getenv("TEST_STAT");
  else if (!strcmp(p,"/sys/fs/cgroup/sox-resident-test/memory.current")) {
    /* Measure the same process, at the instant admission reads the unit.
     * Anonymous resident bytes are distinct from the file cache. */
    FILE *status=f("/proc/self/status","r");
    char line[256]; unsigned long long anon=0;
    if (!status) abort();
    while (fgets(line,sizeof(line),status))
      if (sscanf(line,"RssAnon: %llu kB",&anon)==1) break;
    fclose(status);
    p=getenv("TEST_CURRENT");
    FILE *current=f(p,"w");
    if (!current) abort();
    fprintf(current,"%llu\n",anon*1024+2ULL*1024*1024);
    fclose(current);
  }
  else if (!strncmp(p,"/sys/fs/cgroup/",15)) p="/dev/null";
  return f(p,m);
}
/* Let the threaded jobs start their full team on any host. */
int omp_get_num_procs(void){return 16;}
FILE *fopen(const char *p,const char *m){return redirect(p,m,0);}
FILE *fopen64(const char *p,const char *m){return redirect(p,m,1);}
'''
RUNNER=r'''
#define _GNU_SOURCE
#include <sys/wait.h>
#include <sys/resource.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
int main(int n,char **v) {
  struct rusage r; int s; pid_t p;
  if(n<2 || (p=fork())<0)return 125;
  if(!p){execv(v[1],v+1);_exit(125);}
  if(wait4(p,&s,0,&r)<0)return 125;
  fprintf(stderr,"PEAK_KIB=%ld\n",r.ru_maxrss);
  return WIFEXITED(s)?WEXITSTATUS(s):128+WTERMSIG(s);
}
'''
UNIT=r'''#!/bin/sh
cg=/sys/fs/cgroup$(cut -d: -f3 /proc/self/cgroup)
"$@"; rc=$?
printf 'CGROUP_PEAK=%s OOM_KILL=%s\n' "$(cat "$cg/memory.peak")" "$(awk '$1=="oom_kill"{print $2}' "$cg/memory.events")" >&2
exit "$rc"
'''
def main():
    p=argparse.ArgumentParser()
    p.add_argument('--sox',type=pathlib.Path,required=True)
    p.add_argument('--inputs',type=pathlib.Path,required=True)
    p.add_argument('--budgets',default=','.join(map(str,range(8,129))))
    p.add_argument('--budget-kib',action='store_true',help='interpret budgets in KiB for boundary tests')
    p.add_argument('--systemd',action='store_true')
    p.add_argument('--scratch',type=pathlib.Path,help='disk-backed temporary directory (not tmpfs)')
    p.add_argument('--jobs',default='wav-encode,wav-decode,flac-decode,wide-transcode,vorbis-decode,wavpack-decode,w64-decode,'
                   'f64-threads-encode,f64-threads-encode-512,f64-threads-decode,f64-threads-transcode,threads-decode,threads-adapter-decode')
    p.add_argument('--serial',action='store_true',help='run the threaded jobs without --multi-threaded')
    a=p.parse_args()
    inp=a.inputs.resolve()
    dsd=str(inp/'dsd/stereo-sines.dsd64.dsf')
    jobs=[('wav-encode',[str(inp/'stereo-sines.wav'),'-r','dsd64'],'dsf',16),
          ('wav-decode',[dsd,'-b','24','-r','88200'],'wav',16),
          ('flac-decode',[dsd,'-b','24','-r','88200'],'flac',16),
          ('wide-transcode',['--precision','64',dsd,'-r','dsd1024'],'dsf',32),
          ('vorbis-decode',['-R',dsd,'-r','88200'],'ogg',32),
          ('wavpack-decode',[dsd,'-b','24','-r','88200'],'wv',32),
          ('w64-decode',[dsd,'-b','24','-r','88200'],'w64',32),
          # Optional boundary reproducer: nonidentity paired SRC also makes
          # substantial allocations after the FLAC writer starts.
          ('flac-rate-decode',[dsd,'-b','24','-r','48000'],'flac',32),
          ('flac-effect-decode',[dsd,'-b','24','-r','48000'],'flac',32),
          # Native binary64 with a worker team of up to 16 threads. The
          # required budget is the lowest one that the same serial job needs
          # at 2.0.1 (e97f5143, simulated, --serial), rounded up to 8 MiB:
          # tight budgets must fall back to fewer threads, not refuse.
          ('f64-threads-encode',['--multi-threaded','--precision','64',str(inp/'stereo-sines.wav'),'-r','dsd64'],'dsf',16),
          ('f64-threads-encode-512',['--multi-threaded','--precision','64',str(inp/'stereo-sines.wav'),'-r','dsd512'],'dsf',32),
          ('f64-threads-decode',['--multi-threaded','--precision','64','--decode','mastering',dsd,'-r','48000',
                                 '-t','wav','-e','floating-point','-b','64'],'wav',16),
          # Standard precision on the team (2.0.4): what 618d81ed admits with
          # this command, through the lane source and the input adapter.
          ('threads-decode',['--multi-threaded',dsd,'-b','24','-r','48000'],'wav',32),
          ('threads-adapter-decode',['--multi-threaded','-v','.5',dsd,'-b','24','-r','48000'],'wav',24),
          ('f64-threads-transcode',['--multi-threaded','--precision','64',dsd,'-r','dsd1024'],'dsf',32)]
    bad=0
    with tempfile.TemporaryDirectory(dir=a.scratch) as tmp:
        t=pathlib.Path(tmp)
        (t/'p.c').write_text(PRELOAD);(t/'r.c').write_text(RUNNER)
        (t/'one.sh').write_text(UNIT);(t/'one.sh').chmod(0o755)
        subprocess.run(['cc','-shared','-fPIC','-o',str(t/'p.so'),str(t/'p.c'),'-ldl'],check=True)
        subprocess.run(['cc','-O2','-o',str(t/'runner'),str(t/'r.c')],check=True)
        env=dict(os.environ,LC_ALL='C',OMP_NUM_THREADS='2')
        for name,args,ext,must in jobs:
            if name not in a.jobs.split(','):continue
            threaded='--multi-threaded' in args
            env['OMP_NUM_THREADS']='16' if threaded else '2'
            if threaded and a.serial:args=[x for x in args if x!='--multi-threaded']
            out=t/('out.'+ext)
            cmd=[str(t/'runner'),str(a.sox.resolve()),*args,str(out)]
            if name=='flac-effect-decode':cmd+=['gain','-3']
            sentinel=b'previous destination\x00\xff\n'
            sentinel_digest=hashlib.sha256(sentinel).hexdigest()
            def run(m,existing=False):
                out.unlink(missing_ok=True)
                if existing:out.write_bytes(sentinel)
                budget=(m*(1024 if a.budget_kib else 1048576)) if m else 32768*1048576
                e=dict(env);c=cmd
                if m and a.systemd:
                    c=['systemd-run','--user','--wait','--pipe','--quiet','--collect',
                       '-p',f'MemoryMax={budget}','-p','MemorySwapMax=0',str(t/'one.sh'),*cmd]
                else:
                    (t/'mem').write_text('MemAvailable: 33554432 kB\n')
                    (t/'cg').write_text('0::/sox-resident-test\n')
                    (t/'max').write_text(f'{budget}\n')
                    (t/'stat').write_text('inactive_file 0\n')
                    e.update(LD_PRELOAD=str(t/'p.so'),TEST_MEMINFO=str(t/'mem'),
                             TEST_CGROUP=str(t/'cg'),TEST_MAX=str(t/'max'),
                             TEST_STAT=str(t/'stat'),TEST_CURRENT=str(t/'current'))
                # Detect even a transient creation followed by cleanup.
                libc=ctypes.CDLL(None,use_errno=True)
                fd=libc.inotify_init1(os.O_NONBLOCK|os.O_CLOEXEC)
                if fd<0 or libc.inotify_add_watch(fd,os.fsencode(t),0x100|0x80)<0:
                    raise OSError(ctypes.get_errno(),'inotify output creation watch')
                try:
                    q=subprocess.run(c,env=e,capture_output=True,text=True)
                    try:events=os.read(fd,65536)
                    except BlockingIOError:events=b''
                finally:os.close(fd)
                created=False;pos=0
                while pos<len(events):
                    _,mask,_,n=struct.unpack_from('iIII',events,pos)
                    created|=events[pos+16:pos+16+n].rstrip(b'\0')==os.fsencode(out.name)
                    pos+=16+n
                import re
                peak=re.search(r'PEAK_KIB=(\d+)',q.stderr)
                cg=re.search(r'CGROUP_PEAK=(\d+) OOM_KILL=(\d+)',q.stderr)
                dig=hashlib.sha256(out.read_bytes()).hexdigest() if out.exists() else '-'
                return q.returncode,int(peak[1]) if peak else -1,dig,cg,q.stderr,created
            rc,rss,baseline,_,err,_=run(None)
            if rc or baseline=='-':raise RuntimeError((name,rc,err))
            if threaded and not a.serial:
                with_team=cmd
                cmd=[x for x in cmd if x!='--multi-threaded']
                rc,_,serial,_,err,_=run(None)
                cmd=with_team
                if rc or serial!=baseline:raise RuntimeError((name,'threads change the output',rc,err))
            print(f'BASE {name} peak={rss}KiB sha256={baseline}',flush=True)
            for m in map(int,a.budgets.split(',')):
                kib=m if a.budget_kib else m*1024
                for existing in (False,True):
                    rc,rss,dig,cg,err,created=run(m,existing)
                    expected=sentinel_digest if existing else '-'
                    ok=0<rss<=kib and ((rc==0 and dig==baseline) or
                        (rc==2 and dig==expected and not created and kib<must*1024))
                    if a.systemd:ok=ok and bool(cg) and int(cg[1])<=kib*1024 and int(cg[2])==0
                    bad+=not ok
                    print(f'{"PASS" if ok else "FAIL"} {name} {m}{"KiB" if a.budget_kib else "MiB"} rc={rc} peak={rss}KiB sha256={dig} created={created} existing={existing}'+
                          (f' cgroup={cg[1]} oom={cg[2]}' if cg else ''),flush=True)
                    if not ok:print(err[-500:],flush=True)
    return bool(bad)
if __name__=='__main__':raise SystemExit(main())
