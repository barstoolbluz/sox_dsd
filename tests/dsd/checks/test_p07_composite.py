#!/usr/bin/env python3
"""Independent finite-composite DSD->F64 validation across 48-kHz rates.

The intermediate FIR is rebuilt as direct equivalent polynomial convolution
from actual shipped decoder coefficient *values*, not production ring/filter state.
The final SRC uses independently designed 180dB Kaiser-windowed-sinc FIR.
No LSB proof is transferred from the FIR stage to the final SRC.

The input is a square wave of period 1024 native bits and the stream holds a
whole number of periods, so its true continuation is the same square wave.
Since 1.1.4 the decoder continues the stream at both edges instead of
extending it with zeros; the reference is therefore built from the periodic
extension of the input (EXT bits on each side), which checks the edge
continuation against the true one. 1.1.3, with zero extension, missed this
reference by about -6 dBFS at the edges; 1.1.4 meets it within about
-114 dBFS.
"""
from __future__ import annotations

# Allow standalone test tools to resolve their relocated sibling modules.
from pathlib import Path as _DSDPath
import sys as _DSDSys
_DSD = _DSDPath(__file__).resolve().parents[1]
_DSDSys.path[:0] = [str(_DSD / _part) for _part in
                    ('support', 'phases', 'generators', 'qualification',
                     'benchmarks', 'checks')] + [str(_DSD)]

import argparse
import json
import math
from pathlib import Path
import subprocess
try:
    import numpy as np
    from scipy.signal import firwin,resample_poly,fftconvolve
    from certify_filters import load_coefficients
    from current_mastering_112 import active_p06_master256
except ImportError as error:
    print(f"UNRUN required P07 composite reference (missing {error.name})", file=__import__("sys").stderr)
    raise SystemExit(2) from None

N=262144
EXT=147*1024  # whole periods on each side; EXT/D is a multiple of every output ratio's 147
CASES=(('master64',48000),('master128',96000),('master256',192000),
       ('wide64',48000),('wide128',96000),('wide256',192000),
       ('master64',88200),('wide128',176400))


def effective_filter(banks,names):
    filt=np.array([1.],dtype=np.float64)
    for stage,name in enumerate(names):
        unit=np.zeros((len(banks[name])-1)*(1<<stage)+1,dtype=np.float64)
        unit[::1<<stage]=banks[name]
        filt=np.convolve(filt,unit)
    return filt


def reference(profile,meta,rate,banks):
    h=effective_filter(banks,meta['stage_banks'])
    G,D=meta['delay_native_frames'],meta['factor']
    n=np.arange(-EXT,N+EXT)
    x=np.where((n//512)&1,-1.,1.)
    signal=fftconvolve(x,h)
    before=EXT//D
    mid=signal[EXT+G+np.arange(-before,(N+D-1)//D+before)*D]
    if rate==meta['intermediate_hz']:
        return mid[before:]
    up=rate//math.gcd(rate,meta['intermediate_hz'])
    down=meta['intermediate_hz']//math.gcd(rate,meta['intermediate_hz'])
    assert before*up%down==0
    high=max(up,down)
    taps=401*high+1
    if taps%2==0:taps+=1
    fir=firwin(taps,0.975/high,window=('kaiser',18.9))
    return resample_poly(mid,up,down,window=fir)[before*up//down:]


def main():
    ap=argparse.ArgumentParser()
    ap.add_argument('--unit',type=Path,required=True)
    ap.add_argument('--results',type=Path,required=True)
    a=ap.parse_args()
    manifest=json.loads((Path(__file__).parents[1]/'reference'/'p06_coefficients.json').read_text())
    banks=load_coefficients()
    manifest,banks=active_p06_master256(manifest,banks)
    rows=[]
    for key,output in CASES:
        meta=manifest['profiles'][key]
        native=meta['native_hz']
        family=int(key.startswith('wide'))
        cp=subprocess.run([str(a.unit.resolve()),'--dsd',str(native),str(output),
                           str(family),str(N)],capture_output=True,timeout=90)
        if cp.returncode:
            raise RuntimeError((key,output,cp.returncode,cp.stderr.decode(errors='replace')[:250]))
        got=np.frombuffer(cp.stdout,dtype='<f8')
        length=(N*output+native//2)//native
        assert len(got)==length,(key,output,len(got),length)
        ref=reference(key,meta,output,banks)[:length]
        assert len(ref)==length,(key,output,len(ref),length)
        err=np.abs(got-ref)
        edge=max(64,length//10)
        interior=err[edge:-edge] if length>2*edge else err
        row=dict(profile=key,native_hz=native,output_hz=output,
                 frames=length,max_abs=float(err.max(initial=0)),
                 interior_abs_max=float(interior.max(initial=0)),
                 rms=float(np.sqrt(np.mean(err*err))),
                 interior_rms=float(np.sqrt(np.mean(interior*interior))),
                 comparator='independent equivalent FIR convolution of current shipped coefficients over the '
                            'periodic extension of the input; separate windowed-sinc SRC')
        # A separate composite tolerance; do not apply the P06 FIR LSB
        # envelope. Endpoints: 1e-5, the edge continuation against the true
        # one (worst measured about 2e-6 at the DSD64 start).
        if row['interior_abs_max'] > 2.e-9 or row['max_abs'] > 1.e-5:
            raise AssertionError(f'finite composite reference tolerance exceeded: {row}')
        rows.append(row)
        print(f'{key} -> {output}: max={row["max_abs"]:.6g}, '
              f'interior={row["interior_abs_max"]:.6g}',flush=True)
    result=dict(schema='sox.dsd.p07.independent-finite-composite.v1',
                description='End-to-end samples and count at original native clock, including boundaries '
                            '(reference: periodic extension of the input, its true continuation)',
                interior_tolerance_abs=2.e-9,full_endpoint_tolerance_abs=1.e-5,
                cases=rows)
    a.results.mkdir(parents=True,exist_ok=True)
    path=a.results/'composite-reference.json'
    tmp=path.with_suffix('.tmp');tmp.write_text(json.dumps(result,indent=2,sort_keys=True)+'\n');tmp.replace(path)
    return 0
if __name__=='__main__':raise SystemExit(main())
