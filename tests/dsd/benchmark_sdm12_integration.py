#!/usr/bin/env python3
"""Paired end-to-end stereo throughput and CPU cost; diagnostic, not native admission."""
import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import platform
import resource
import statistics
import struct
import subprocess
import tempfile
import time
import wave


def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--sox',type=Path,required=True);ap.add_argument('--out',type=Path,required=True)
    ap.add_argument('--seconds',type=int,default=1);ap.add_argument('--trials',type=int,default=3)
    a=ap.parse_args();assert a.seconds>=1 and a.trials>=3
    fs=44100; n=fs*a.seconds
    data=dict(scope='end-to-end WAV to stereo DSF, includes SRC, FIR, modulation, packing, I/O and process lifecycle; non-target diagnostic',host=platform.uname()._asdict(),cpu_model=next((v.split(':',1)[1].strip() for v in Path('/proc/cpuinfo').read_text().splitlines() if v.startswith('model name')),None),affinity=sorted(os.sched_getaffinity(0)),cpu_quota=Path('/sys/fs/cgroup/cpu.max').read_text().strip() if Path('/sys/fs/cgroup/cpu.max').exists() else None,sox_sha256=hashlib.sha256(a.sox.read_bytes()).hexdigest(),audio_seconds=a.seconds,trials=a.trials,rows=[])
    with tempfile.TemporaryDirectory() as tmp:
        d=Path(tmp);inp=d/'stereo.wav'
        with wave.open(str(inp),'wb') as f:
            f.setnchannels(2);f.setsampwidth(2);f.setframerate(fs)
            f.writeframes(b''.join(struct.pack('<hh',round(32767*.85*math.sin(2*math.pi*997*i/fs)),round(32767*.75*math.sin(2*math.pi*1531*i/fs))) for i in range(n)))
        data['input_sha256']=hashlib.sha256(inp.read_bytes()).hexdigest()
        modes=[('serial',0),*[('parallel',w) for w in range(4)]]
        results={k:[] for k in modes};expected=None
        for trial in range(a.trials):
            order=modes[trial%len(modes):]+modes[:trial%len(modes)]
            if trial%2:order.reverse()
            for mode,w in order:
                out=d/'out.dsf';report=d/'out.json';out.unlink(missing_ok=True);report.unlink(missing_ok=True)
                args=[str(a.sox),'--encode','sdm12','--sdm12-workers',str(w),'--report',str(report),str(inp),'-r','dsd64',str(out)]
                if mode=='parallel':args.insert(1,'--multi-threaded')
                r0=resource.getrusage(resource.RUSAGE_CHILDREN);load=os.getloadavg();t=time.monotonic();p=subprocess.run(args,check=True,capture_output=True,text=True,env={**os.environ,'OMP_NUM_THREADS':'2'});elapsed=time.monotonic()-t;r1=resource.getrusage(resource.RUSAGE_CHILDREN)
                cpu=r1.ru_utime+r1.ru_stime-r0.ru_utime-r0.ru_stime;j=json.loads(report.read_text());assert j['status']=='complete' and int(j['output']['native_completed_frames'])==2822400*a.seconds
                digest=hashlib.sha256(out.read_bytes()).hexdigest();assert expected is None or expected==digest;expected=digest
                enc=j['processing']['encoder'];assert all(e['sdm12_status']==0 for e in enc)
                row=dict(trial=trial,mode=mode,requested_workers_per_channel=w,wall_seconds=elapsed,cpu_seconds=cpu,real_time_multiple=a.seconds/elapsed,packed_file_sha256=digest,workers=[{k:e[k] for k in ('sdm12_workers_min','sdm12_workers_max','sdm12_worker_calls','sdm_kernel_actual')} for e in enc],load=load)
                data['rows'].append(row);results[(mode,w)].append(row);a.out.write_text(json.dumps(data,indent=2)+'\n');print(mode,w,trial,round(elapsed,3),round(cpu,3),flush=True)
        data['medians']=[dict(mode=mode,requested_workers_per_channel=w,wall_seconds_per_audio_second=statistics.median(r['wall_seconds']/a.seconds for r in results[(mode,w)]),cpu_seconds_per_audio_second=statistics.median(r['cpu_seconds']/a.seconds for r in results[(mode,w)]),real_time_multiple=statistics.median(r['real_time_multiple'] for r in results[(mode,w)])) for mode,w in modes]
        a.out.write_text(json.dumps(data,indent=2)+'\n')
        print(json.dumps(data['medians'],indent=2))
if __name__=='__main__':main()
