#!/usr/bin/env python3
"""Conditional universal LP64 *paced SRC* resource envelope.
Inputs are source-projected all upsampling pairs, all DFT minima and role
pairs. Downsampling analytic premises documented in P51 report; not RSS."""
from pathlib import Path
import sys
R=Path(sys.argv[1])
def pow2(x):return 1<<(x-1).bit_length()
def high():
    # Overbound each of the structurally possible normalized high-rate paths.
    # 16 half stages pessimistically counted even if the true count is less.
    D=65536;meta=240+20*168+8;coef=65536*8+64*8192*4*8
    allrows=[]
    for kinds in ('D','DP','PD'):
        H=[];B=Q=128;bias=0
        for k in 'H'*16+kinds:
            if k=='H':
                H.append(52+Q); B=(B+1)//2;Q=B;bias=(bias+26+1)//2
            elif k=='D':
                H.append(D+Q);B=5*(D+B)+8;Q=B+D;bias=5*(bias+D)+8
            else:
                H.append(64+Q);B=2*B+1;Q=B+1;bias=2*(bias+64)+2
        H.append(bias+1+Q)
        caps=[pow2(8*h+16384) for h in H]
        restored=[16*h+32768 for h in H]
        # One DFT and at most one poly; use both coefficients even for D-only.
        steady=64*(sum(caps)+meta)+coef
        peak=steady+max(caps)
        stereo=2*(sum(restored)+meta+max(restored))+coef
        allrows.append((kinds,steady,peak,stereo,max(H)))
    for row in allrows: print('high',*row,sep='\t',file=sys.stderr)
    return tuple(max(r[i] for r in allrows) for i in (1,2,3))
def read(p,expected):
    rows={}
    for l in p.read_text().splitlines():
        a,m,n,steady,peak,stereo,src,meta,coef,raw,D,poly,stages,pad=map(int,l.split('\t'))
        assert n==expected and m not in rows and peak>=steady and D<=2**24 and stages<=19
        rows[m]=(steady,peak,stereo,raw,D)
    assert set(rows)==set(range(8,17))
    return rows
h=high()
roles=[(88200,2822400),(176400,5644800),(352800,11289600),(352800,22579200),(176400,22579200),(705600,45158400),(176400,45158400)]
print('working\tnative\tdft_min\tordinary_64_both_roles_upper\texperimental_stereo_restored_both_roles_upper\tfilter_startup_extra\tfft_cache_growth_extra\tcheckpoint_extra\tordinary_partial_total\tstereo_partial_total')
for w,n in roles:
    a=read(R/f'all-up-{w}.tsv',w);b=read(R/f'native-{w}-{n}.tsv',1)
    for m in range(8,17):
        A=max(a[m][1],h[1]);B=b[m][1]
        # Sum two separate serial peaks; deliberately count two overlap terms.
        ordinary=A+B;stereo=max(a[m][2],h[2])+b[m][2]
        # At most one raw filter materialization at a time in serial init.
        raw=max(a[m][3],b[m][3],64*8192*8)
        D=max(a[m][4],b[m][4],65536)
        # br <= D unsigned ints (actual sqrt bound), sc and sc_f each D/2.
        # old/new entire arrays coexist <=2*(4D+4D+2D).
        # Fresh job cache or previously bounded cache only.
        cache=20*D
        cp=32*1024**2
        print(w,n,m,ordinary,stereo,raw,cache,cp,ordinary+raw+cache,stereo+raw+cache+cp,sep='\t')
