#!/usr/bin/env python3
"""Controls for the analytic downsampling envelope, not exhaustive enumeration."""
import subprocess,sys
from pathlib import Path
rows=[l.split('\t') for l in Path(sys.argv[2]).read_text().splitlines()]
assert {r[1] for r in rows}=={'D','DP','PD'}
limits=[max(int(r[i]) for r in rows) for i in (2,3,4)]
count=0
for w in (88200,176400,352800,705600):
    rates={w+1,2**32-1,2**32-2}
    for k in range(17):
        for z in (w*(1<<k),3*w*(1<<k)//2):
            rates.update(z+d for d in (-2,-1,0,1,2) if w<z+d<2**32)
    for a in sorted(rates):
        s=subprocess.check_output([sys.argv[1],str(w),str(a)],text=True)
        lines=s.splitlines();assert len(lines)==9
        for line in lines:
            b,m,n,steady,peak,stereo,*_=map(int,line.split('\t'))
            assert b==w and n==1 and 8<=m<=16
            assert all(v<=cap for v,cap in zip((steady,peak,stereo),limits)),(a,w,m,line,limits)
        count+=1
print(f'PASS {count} distinct high-clock boundary pairs x 9 minima')
