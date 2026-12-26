#!/usr/bin/env python3
"""Compare native frontend word receipts of test_p40_edges (baseline:
SoX DSD 1.1.3; candidate: the idle-cycle continuation). Unaffected words must
be exact; words may change only within the native FIR support of an edge
whose decisions are an exact balanced idle cycle. For the lut tier, whose
direct and table sums round differently, a changed word must still lie in
that support. Later edge work (linear prediction at the other edges) is out
of scope of this comparison.
usage: verify_p40_edges.py BASELINE CANDIDATE"""
import math,sys
from pathlib import Path
from itertools import zip_longest
total=changed=outside=affected=rows=0
signal_peak=0
for a,b in zip_longest(Path(sys.argv[1]).open(),Path(sys.argv[2]).open()):
    assert a is not None and b is not None, 'receipt length'
    a=a.rstrip('\n').split('\t');b=b.rstrip('\n').split('\t')
    assert a[:12]==b[:12],(a[:12],b[:12])
    rate,profile,kernel,n,ch,byte,mixed,c,D,G,left,right=a[:12]
    n,c,D,G,left,right,mixed=map(int,(n,c,D,G,left,right,mixed))
    assert len(a)==len(b)==12+(n+D-1)//D
    rows+=1
    for i,(old,new) in enumerate(zip(a[12:],b[12:])):
        can_change=(left and i*D<G) or (right and i*D+G>=n)
        x=float.fromhex(new)
        assert math.isfinite(x)
        total+=1
        affected+=bool(can_change)
        outside+=not can_change
        if old!=new:
            assert can_change,('changed outside claimed native FIR support',a[:12],i,old,new)
            changed+=1
        if mixed and c==5 and n>=12001:
            signal_peak=max(signal_peak,abs(x))
assert rows and total and changed and outside and signal_peak>.1
print(f'PASS rows={rows} words={total} unchanged={total-changed} changed={changed} allowed_support={affected} outside_support={outside} nonmusical_signal_peak={signal_peak:.9g}')
