#!/usr/bin/env python3
"""Compare the dry projection to retained real P40E descriptor receipts.
No actual historical campaign is repeated."""
from pathlib import Path
import subprocess,sys,os
root=Path(sys.argv[1]);exe=sys.argv[2]
expected={}
for n in (8,10,12,16):
    for l in (root/f'min{n}'/'plan-boundaries.tsv').read_text().splitlines():
        t,a,b,*_=l.split('\t')
        expected.setdefault((int(a),int(b)),[]).append(f'{n}\t{l}')
assert len(expected)==564
total=0
for (a,b),lines in expected.items():
    proc=subprocess.run([exe,str(b),str(a)],env={**os.environ,'P51_COMPARE':'1'},capture_output=True,text=True,check=True)
    actual=[l for l in proc.stderr.splitlines() if int(l.split('\t')[0]) in (8,10,12,16)]
    if sorted(actual)!=sorted(lines):
        print('MISMATCH',a,b, set(lines)-set(actual),set(actual)-set(lines),file=sys.stderr);raise SystemExit(1)
    total+=len(lines)
print(f'PASS exact descriptor and padding records: {len(expected)} pairs, {total} rows')
