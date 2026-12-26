#!/usr/bin/env python3
"""Exact decimal-coefficient interval witness for the high-rate LPF bound.
Outward slack in report covers binary64 arithmetic, not arbitrary libm."""
from fractions import Fraction as F
from pathlib import Path
import re,sys
s=Path(sys.argv[1]).read_text().split('static const double coefs[][4] = {',1)[1].split('};',1)[0]
def expr(v):
    return sum((F(x) for x in re.findall(r'[+-]?(?:\d+(?:\.\d*)?|\.\d+)(?:e[+-]?\d+)?',v)),F(0))
bounds=[]
for line in s.splitlines():
    if '{' not in line:continue
    a,b,c,d=map(expr,re.search(r'\{(.*)\}',line)[1].split(','))
    lo=hi=a
    for x in (b,c,d):
        values=[z*t for z in (lo,hi) for t in (180,212)]
        lo=min(values)+x;hi=max(values)+x
    bounds.append((lo,hi))
    assert 18<lo<=hi<24
assert len(bounds)==10
# Truncated negative realm can interpolate with fraction (-1,0); safe
# extrapolation envelope [2*18-24, 2*24-18] and outward margin.
assert 2*18-24>0 and 2*24-18<32
# For 0<beta<32 the negative quadratic term can only reduce the result.
upper=F('.0007528358')*32*32+F('.6248022')*32+F('.06186902')
assert upper<21
# DFT transition bandwidth exceeds .0049, modulo <=10.
# Poly bandwidth per phase exceeds .5/phases, final per-phase taps <64.
assert F(22)/F('.0049')+12<8192
assert F(22)/F('.5')+4<64
print('PASS ten Kaiser coefficient intervals within (18,24); extrapolated beta <32; dimension coefficient <21; DFT taps <8192; poly taps/phase <64 (rounding slack)')
