#!/usr/bin/env python3
"""Differential qualification against frozen R6, with durable per-case receipts.
Run from any directory. No original research binary is linked into SoX.
"""
import argparse, hashlib, json, os, subprocess, sys, tempfile
from pathlib import Path

def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--r13',type=Path,required=True);p.add_argument('--unit',type=Path,required=True);p.add_argument('--out',type=Path,required=True);mode=p.add_mutually_exclusive_group();mode.add_argument('--recovery-only',action='store_true');mode.add_argument('--witness-only',action='store_true');p.add_argument('--frequency',type=int,choices=(0,1000,10000,21997),action='append');p.add_argument('--resume-from',type=Path,action='append',default=[]);p.add_argument('--tier',choices=('portable','avx2','avx512'),action='append');p.add_argument('--workers',type=int,choices=range(4),action='append');a=p.parse_args()
    root=a.r13.resolve();unit=a.unit.resolve();out=a.out.resolve();resume=[q.resolve() for q in a.resume_from];sys.path.insert(0,str(root/'tools'));os.chdir(root)
    import numpy as np
    from qualify_r4 import C,State,Stats,backend,call,coeff,controller,load_candidate,CID,signals,fixture,FS,stats
    from bench_r9_adaptive import heldout
    oracle=root/'build/libsdm7-r6-portable.so';lib,fn=backend(oracle);row=load_candidate(CID);c=coeff(row);v=controller(row)
    tiers=a.tier or ['portable','avx2','avx512'];workers=a.workers if a.workers is not None else range(4)
    manifest={'oracle_sha256':hashlib.sha256(oracle.read_bytes()).hexdigest(),'controller':CID,'unit_sha256':hashlib.sha256(unit.read_bytes()).hexdigest(),'rows':[]}
    prior={}
    for path in resume:
        old=json.loads(path.read_text());assert all(old[k]==manifest[k] for k in ('oracle_sha256','controller','unit_sha256')),('incompatible receipt',str(path))
        for rec in old['rows']:
            if rec.get('match') is True and rec.get('returncode')==0 and rec.get('sha256')==rec.get('expected_sha256'):
                prior[(rec['case'],rec['tier'],rec['workers'],rec['irregular'])]=rec
    def save():
        out.parent.mkdir(parents=True,exist_ok=True);tmp=out.with_suffix('.tmp');tmp.write_text(json.dumps(manifest,indent=2)+'\n');tmp.replace(out)
    with tempfile.TemporaryDirectory(prefix='sdm7-parity-') as tmp:
        d=Path(tmp);inp=d/'input.bin';output=d/'out.bin';cases=[] if a.witness_only else list(signals(8192))+list(heldout(8192))
        if not a.recovery_only:cases.extend((f'witness-{f}',np.tile(fixture(f),2)[:FS*5//4],0.) for f in (a.frequency or (0,1000,10000,21997)))
        for name,x,dc in cases:
            x=np.full(8192,dc,dtype=np.float64) if x is None else np.ascontiguousarray(x,dtype=np.float64);n=len(x);x.tofile(inp)
            s=State();r=Stats();rc,y=call(fn,c,v,s,r,n,x,0.,True);assert rc==0 and r.samples==n,(name,rc,r.samples)
            expected=y.tobytes()+bytes(s)+bytes(r);expected_sha=hashlib.sha256(expected).hexdigest()
            if name.startswith('witness-'):
                f=name.split('-')[1];ref=json.loads((root/'evidence/measurement'/CID/(f+'.json')).read_text());assert ref['bits_sha256']==hashlib.sha256(np.packbits(y>0,bitorder='big').tobytes()).hexdigest() and ref['state_hex']==[z.hex() for z in s.s] and ref['stats']==stats(r),name
            for tier in tiers:
                env={**os.environ,'SOX_DSD_SDM7_BACKEND':tier}
                for w in workers:
                    for chunk in (0,1):
                        key=(name,tier,w,bool(chunk));cached=prior.get(key)
                        if cached and cached['expected_sha256']==expected_sha and cached['samples']==n:
                            manifest['rows'].append(cached);save();print(name,tier,w,chunk,'REUSED verified receipt',flush=True);continue
                        run=subprocess.run([str(unit),str(inp),str(output),str(w),str(chunk)],env=env,capture_output=True,text=True,timeout=1800)
                        rec={'case':name,'tier':tier,'workers':w,'irregular':bool(chunk),'samples':n,'returncode':run.returncode,'stderr':run.stderr.strip()}
                        if run.returncode==0:
                            actual=output.read_bytes();rec['sha256']=hashlib.sha256(actual).hexdigest();rec['expected_sha256']=expected_sha;rec['match']=actual==expected
                        else:rec['match']=False
                        manifest['rows'].append(rec);save();print(name,tier,w,chunk,'PASS' if rec['match'] else 'FAIL',rec['stderr'],flush=True)
                        assert rec['match'],rec
    print('PASS',len(manifest['rows']),'complete comparisons',flush=True)
if __name__=='__main__':main()
