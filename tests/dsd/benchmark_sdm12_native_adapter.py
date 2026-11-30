#!/usr/bin/env python3
"""Same-host comparison of R16 full.so and integrated test executables.
Reference one-call and fixed block modes measure Python call plus kernel;
integrated timings additionally include child startup and fixture/output I/O.
Neither a native acceptance receipt nor a replacement for its evaluator."""
import argparse
import json
import os
from pathlib import Path
import resource
import statistics
import subprocess
import sys
import tempfile
import time


def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--r16-root',type=Path,required=True);ap.add_argument('--unit',type=Path,action='append',required=True);ap.add_argument('--out',type=Path,required=True);ap.add_argument('--samples',type=int,default=524288);ap.add_argument('--block',type=int,default=32768);ap.add_argument('--trials',type=int,default=3)
    a=ap.parse_args();assert not sys.flags.optimize and a.samples%32==0 and a.block%32==0 and a.trials>=3
    sys.path.insert(0,str(a.r16_root/'r16'));import native as ref
    b=ref.b;np=b.np;assert np.__version__=='2.3.5';path=a.r16_root/'r16/bin/full.so';assert b.fsha(path)=='e33660958d4bce623642cbca5c6250265f77aac56606683cfdb00b0a86b8b287'
    lib=b.library(path);p,_=ref.frozen(b.BYID[ref.CID[1]],**ref.OPTS);n=a.samples;x=ref.fixture_bytes((ref.CID[1],'tone',.5,1000,20261127),n)
    original=os.sched_getaffinity(0);cpus=sorted(original);assert len(cpus)>=4
    data=dict(reference_sha256=b.fsha(path),unit_sha256={str(i):b.fsha(u) for i,u in enumerate(a.unit)},fixture_sha256=b.sha(x.tobytes()),samples=n,block=a.block,cpus=cpus[:4],rows=[])
    try:
        with tempfile.TemporaryDirectory() as d:
            inp,out,st=(Path(d)/k for k in ('in','out','state'));inp.write_bytes(x.tobytes())
            for w in range(4):
                os.sched_setaffinity(0,set(cpus[:w+1]));q=ref.wrapper(lib,w);modes=['reference-one-call','reference-block']+[f'integrated-{i}' for i in range(len(a.unit))];vals={m:[] for m in modes};expected=None
                for i in range(a.trials):
                    for mode in modes[i%len(modes):]+modes[:i%len(modes)]:
                        if mode.startswith('integrated-'):
                            unit=a.unit[int(mode.split('-')[1])];u=resource.getrusage(resource.RUSAGE_CHILDREN);t=time.perf_counter_ns()
                            v=subprocess.run([str(unit),str(inp),str(out),str(st),str(n),'1',str(w),'0','101','1'],check=True,capture_output=True,text=True)
                            wall=time.perf_counter_ns()-t;u2=resource.getrusage(resource.RUSAGE_CHILDREN);cpu=(u2.ru_utime+u2.ru_stime-u.ru_utime-u.ru_stime)*1e9;y=np.frombuffer(out.read_bytes(),dtype=np.int8);s=b.State.from_buffer_copy(st.read_bytes());actual=v.stdout.strip()
                        else:
                            s=b.init(lib);t=time.perf_counter_ns();c=time.process_time_ns();ys=[];step=n if mode=='reference-one-call' else a.block
                            for off in range(0,n,step):
                                k=min(step,n-off);y,rc=b.process(q,p,s,x[off:off+k+63],k);assert rc==0;ys.append(y)
                            y=np.concatenate(ys);wall=time.perf_counter_ns()-t;cpu=time.process_time_ns()-c;actual='reference requested'
                        digest=[b.sha(y.tobytes()),b.sha(b.canon(b.snap(s)))];assert expected is None or expected==digest;expected=digest;vals[mode].append(dict(wall_ns=wall/n,cpu_ns=cpu/n,actual=actual))
                row=dict(workers=w,trials=vals,digests=expected,median={m:dict(wall_ns=statistics.median(z['wall_ns'] for z in vals[m]),cpu_ns=statistics.median(z['cpu_ns'] for z in vals[m])) for m in modes});data['rows'].append(row);a.out.write_text(json.dumps(data,indent=2)+'\n');print(w,row['median'],flush=True)
    finally:os.sched_setaffinity(0,original)
if __name__=='__main__':main()
