#!/usr/bin/env python3
"""Compare both edges on exact low-rate and synthetic high-rate DSD fixtures.

The comparator must be the separately built, verified sox_ng 14.8.0.1
source. No music, timing, or external source retrieval.
"""
import argparse
import hashlib
import pathlib
import subprocess
import tempfile

from test_edge_extended import read_bits, write_dff, ROUTES, run
from test_owner_edge import raw64, peak


def main():
    p=argparse.ArgumentParser(description=__doc__)
    for x in ('sox','comparator','encoder','inputs'):
        p.add_argument('--'+x,required=True,type=lambda s:pathlib.Path(s).resolve())
    p.add_argument('--only',choices=('all','high','low'),default='all')
    a=p.parse_args()
    for exe in (a.sox,a.comparator,a.encoder):
        print('binary',exe,hashlib.sha256(exe.read_bytes()).hexdigest(),flush=True)
    version=subprocess.run([str(a.comparator),'--version'],check=True,capture_output=True,text=True)
    assert '14.8.0.1' in version.stdout+version.stderr
    failures=0
    checks=0
    with tempfile.TemporaryDirectory() as td:
        t=pathlib.Path(td)
        cases=[]
        if a.only!='high':
            for rate in (64,128,256):
                cases.append((f'owner-{rate}',rate*44100,48000,
                    tuple(a.inputs/f'M-sil-dsd{rate}.{ext}' for ext in ('dsf','dff'))))
        if a.only!='low':
            sw=t/'silence.wav'
            run(str(a.encoder),'-D','-n','-r',44100,'-c',2,'-b',24,sw,'trim',0,'0.25')
            for rate in (512,1024):
                for mode in ('legacy-encoder','binary64-encoder'):
                    name=f'{mode}-{rate}'
                    native=rate*44100
                    src=t/(name+'.dsf')
                    flags=['--precision','64'] if mode=='binary64-encoder' else []
                    enc=a.sox if flags else a.encoder
                    run(str(enc),'-D',*flags,sw,'-r',native,src)
                    ch=read_bits(src,native)
                    assert len(ch[0])*8==native//4
                    dff=t/(name+'.dff')
                    write_dff(dff,native,ch)
                    cases.append((name,native,12000,(src,dff)))
        for name,native,frames,paths in cases:
            refs=[]
            for src in paths:
                print('fixture',name,src.suffix,hashlib.sha256(src.read_bytes()).hexdigest(),flush=True)
                x=raw64(str(a.comparator),src,t/'ref.wav','legacy',False)
                assert len(x)==2*frames,(name,src,len(x))
                refs.append(x)
            assert refs[0]==refs[1],(name,'comparator container disagreement')
            for route in ROUTES:
                outputs=[]
                for src,ref in zip(paths,refs):
                    vals=raw64(str(a.sox),src,t/'candidate.wav',*route)
                    assert len(vals)==2*frames,(name,route,len(vals))
                    outputs.append(vals)
                    for c in (0,1):
                        for edge,span in (('first',slice(0,96)),('last',slice(-96,None))):
                            measured=peak(vals[span][c::2])
                            ceiling=peak(ref[span][c::2])
                            good=measured<=ceiling
                            checks+=1
                            failures+=not good
                            print('PASS' if good else 'FAIL',name,src.suffix,*route,c,edge,
                                  f'{measured:.8f}',f'{ceiling:.8f}',flush=True)
                assert outputs[0]==outputs[1],(name,route,'candidate container disagreement')
    print(f'checks={checks} failures={failures}',flush=True)
    if failures: raise SystemExit(1)


if __name__=='__main__': main()
