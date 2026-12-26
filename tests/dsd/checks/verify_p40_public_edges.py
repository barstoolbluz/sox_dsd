#!/usr/bin/env python3
"""Compare public decoder receipts of test_p40_public_edges (baseline:
SoX DSD 1.1.3; candidate: the idle-cycle continuation). The non-idle channel
and too-short inputs must be unchanged.
usage: verify_p40_public_edges.py BASELINE CANDIDATE"""
from itertools import zip_longest
from pathlib import Path
import sys
rows=words=changed=nonidle=0
for a,b in zip_longest(Path(sys.argv[1]).open(),Path(sys.argv[2]).open()):
    assert a is not None and b is not None
    a=a.rstrip('\n').split('\t');b=b.rstrip('\n').split('\t')
    assert a[:6]==b[:6] and len(a)==len(b)
    rows+=1
    for x,y in zip(a[6:],b[6:]):
        words+=1;changed+=x!=y
        if a[5]=='1' or int(a[4])<64:
            nonidle+=1;assert x==y,(a[:6],x,y)
assert rows and words and changed and nonidle
print('PASS public rows',rows,'words',words,'changed',changed,'nonidle/short unchanged',nonidle)
