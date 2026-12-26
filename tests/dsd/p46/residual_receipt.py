#!/usr/bin/env python3
"""Coverage checks for unmodified owner residual harness output, not new ceilings."""
import argparse
import math
import re
from pathlib import Path

def check_dsd(lines,expected):
    rows=[line for line in lines if line.strip()]
    if len(rows)<2 or not re.fullmatch(r"binary .+; env -; 96 cuts of 0\.25 s",rows[0]):
        raise ValueError("missing or incorrect 96-cut header")
    if rows[1].split()!= "src rate path floor first med worst last med worst inner max fail".split():
        raise ValueError("incorrect column header")
    seen=set()
    for line in rows[2:]:
        words=line.split()
        if len(words)!=10 or not words[1].startswith('DSD'):
            raise ValueError('invalid or failed residual row: '+line)
        key=(words[0],int(words[1][3:]),words[2])
        if key not in expected or key in seen:
            raise ValueError('unexpected or duplicate residual row: '+line)
        if not all(math.isfinite(float(x)) for x in words[3:9]) or int(words[9])!=0:
            raise ValueError('nonfinite or failed residual row: '+line)
        if float(words[4])>float(words[5]) or float(words[6])>float(words[7]):
            raise ValueError("median exceeds worst: "+line)
        seen.add(key)
    if seen!=expected: raise ValueError('missing residual rows')
    return len(seen)

def main():
    p=argparse.ArgumentParser()
    p.add_argument('log',type=Path)
    p.add_argument('--sdm1024',action='store_true')
    a=p.parse_args()
    rates=(1024,) if a.sdm1024 else (64,128,256,512,1024)
    sources=('sil8','sig8') if a.sdm1024 else ('sil','sig')
    expected={(s,r,path) for s in sources for r in rates for path in ('leg','m48','w48')}
    print('PASS residual coverage',check_dsd(a.log.read_text().splitlines(),expected),'rows; no new numerical ceiling')
if __name__=='__main__':main()
