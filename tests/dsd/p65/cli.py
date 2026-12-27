#!/usr/bin/env python3
"""Graph routes, simulated host memory; actual file operations and synthetic data."""
import os, pathlib, struct, subprocess, sys, wave, hashlib
binary, work=map(pathlib.Path,sys.argv[1:])
work.mkdir()
source=work/'input.wav'
with wave.open(str(source),'wb') as f:
    f.setnchannels(2);f.setsampwidth(4);f.setframerate(48000)
    f.writeframes(b''.join(struct.pack('<i',((i*13)%31-15)*1000000) for i in range(1026)))
good=True
for route in ('normal','auto','mix'):
    for low in (False,True):
        tag=f'{route}-{low}'
        tmp=work/tag;tmp.mkdir()
        out=work/(tag+('.wav' if route=='mix' else '.dsf'))
        cmd=[str(binary),'--precision','32','--single-threaded','--buffer','8388608','--temp',str(tmp)]
        if route=='auto':cmd+=['--auto-headroom']
        if route=='mix':
            ds=work/'normal-False.dsf'
            cmd+=['--combine','mix',str(ds),str(ds),str(out),'dsdpcm','96000']
        else:cmd += [str(source),'-r','dsd64',str(out)]
        r=subprocess.run(cmd,capture_output=True,env=dict(os.environ,P63_MEM_KB='65536' if low else '1048576'))
        ok=(r.returncode==2 and not out.exists() and b'memory admission' in r.stderr) if low else r.returncode==0 and out.exists()
        ok &= not any(tmp.iterdir())
        digest=hashlib.sha256(out.read_bytes()).hexdigest() if out.exists() else '-'
        print(tag,r.returncode,digest,'PASS' if ok else 'FAIL',flush=True)
        if not ok:print(r.stderr.decode(errors='replace'),flush=True)
        good &= ok
sys.exit(not good)
