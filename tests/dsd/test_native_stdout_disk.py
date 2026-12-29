#!/usr/bin/env python3
"""Binary64 native stdout: character devices are not regular files."""
import argparse, os, pathlib, subprocess, tempfile
p=argparse.ArgumentParser()
p.add_argument('--sox',type=pathlib.Path,required=True)
p.add_argument('--pcm',type=pathlib.Path,required=True)
p.add_argument('--dsd',type=pathlib.Path,required=True)
p.add_argument('--disk-only',action='store_true',help='Check only the approved disk-admission scope; the native writer may still refuse a device')
a=p.parse_args()
failures=0
with tempfile.TemporaryDirectory() as td, open(os.devnull,'wb') as null:
    for kind,source,rate in [('pcm',a.pcm,'dsd64'),('transcode',a.dsd,'dsd128')]:
        for fmt in ('dsf','dff'):
            cmd=[str(a.sox.resolve()),'--precision','64',str(source.resolve()),'-r',rate,'-t',fmt,'-']
            with open(pathlib.Path(td)/f'{kind}.{fmt}','wb') as regular:
                for label,dst in [('regular',regular),('null',null)]:
                    r=subprocess.run(cmd,stdout=dst,stderr=subprocess.PIPE,timeout=120)
                    ok=r.returncode==0 and b'disk admission' not in r.stderr
                    if label=='null' and a.disk_only:
                        ok=ok or (r.returncode==2 and b'stdout must be an empty, seekable regular file' in r.stderr and b'disk admission' not in r.stderr)
                    print(kind,fmt,label,'PASS' if ok else 'FAIL',r.returncode,r.stderr.decode(errors='replace').strip())
                    failures+=not ok
            r=subprocess.run(cmd,stdout=subprocess.PIPE,stderr=subprocess.PIPE,timeout=120)
            ok=r.returncode!=0 and b'disk admission' not in r.stderr
            print(kind,fmt,'pipe','PASS' if ok else 'FAIL',r.returncode,r.stderr.decode(errors='replace').strip())
            failures+=not ok
raise SystemExit(bool(failures))
