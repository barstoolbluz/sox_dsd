#!/usr/bin/env python3
"""OI-W2-06: reference samples must not count as user-visible clips."""
import argparse
from pathlib import Path
import re
import subprocess
import tempfile
from test_layout import dff
from reference import fixtures

p=argparse.ArgumentParser()
p.add_argument('--sox',type=Path,required=True)
a=p.parse_args()
effects=[('vol','100'),('vol','100','a','0.05'),('gain','40'),
         ('gain','-n','6'),('dcshift','1'),('dcshift','1','0.05'),
         ('echo','0.8','0.88','60','0.4')]
with tempfile.TemporaryDirectory() as td:
    root=Path(td)
    src=root/'input.dff'
    src.write_bytes(dff([b'SLFT',b'SRGT'],
        tuple(x*512 for x in fixtures.bits(128,2))))
    decoded=root/'decoded.wav'
    out=root/'out.wav'
    def run(source,dest,fx):
        dest.unlink(missing_ok=True)
        q=subprocess.run([str(a.sox.resolve()),'-D','-V3',str(source),
            '-e','signed-integer','-b','32',str(dest),*fx],
            text=True,capture_output=True)
        assert q.returncode==0,q.stderr
        return [s for s in q.stderr.splitlines()
            if re.search(r'clipped \d+ samples|limited \d+ values|output may saturate',s)]
    run(src,decoded,())
    failures=0
    for fx in effects:
        lane=run(src,out,fx)
        ordinary=run(decoded,out,fx)
        assert ordinary,(fx,'fixture did not elicit warning')
        if lane!=ordinary:
            print('FAIL',fx,lane,ordinary)
            failures+=1
        else:
            print('PASS',fx,lane)
    raise SystemExit(bool(failures))
