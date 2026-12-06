#!/usr/bin/env python3
"""Independent binary64, full-sort beam oracle for each 1..63 sample tail.
For nonzero prefix, R6 commits the complete prefix with true lookahead; the
oracle starts from that state and history and commits only the tail.
"""
import argparse, hashlib, json, math, os, subprocess, sys, tempfile
from pathlib import Path
# Also support the owner's isolated Python invocation (-I).
sys.path.insert(0,str(Path(__file__).resolve().parent))
from test_sdm7_reference import TIERS, EXECUTION, atomic_json

def tail(row,x,state,stats,advance):
    p=row['viability'];c=row['sections'];dc=0.
    for i in range(7):dc=dc+p['dc'][i]*state[i]
    # Each item is (rank, code, state, accumulator, DC, history).
    paths=[(0.,0,list(state),0.,dc,stats.history)]
    for k,a in enumerate(x):
        a=float(a);children=[]
        for _,code,s,acc,d,hist in paths:
            for bit in (0,1):
                y=2*bit-1;ns,q=advance(c,s,a,y);e=y-q;dd=d+(y-a);hh=((hist<<1)|bit)&0xfffffff
                if not math.isfinite(q) or abs(q)>p['q_cap']:continue
                if stats.samples+k>=27 and not 4<=hh.bit_count()<=24:continue
                if p['dc_cap']>0 and abs(dd)>p['dc_cap']:continue
                energy=0.
                for j in range(7):
                    v=0.
                    for l in range(j,7):v=v+p['L'][j][l]*ns[l]
                    energy=energy+v*v
                cost=acc+(e*e+p['dcpen']*dd*dd);rank=cost+p['terminal']*energy
                if not math.isfinite(energy) or not math.isfinite(rank) or p['energy_cap']>0 and energy>p['energy_cap']:continue
                children.append((rank,code|(bit<<k),ns,cost,dd,hh))
        paths=sorted(children,key=lambda z:(z[0],z[1]))[:p['width']]
        assert paths,('exhausted',k)
    code=paths[0][1];bits=[];s=list(state)
    for k,a in enumerate(x):
        y=2*((code>>k)&1)-1;bits.append(y);s,q=advance(c,s,float(a),y);e=y-q
        stats.samples+=1;stats.ones+=(y>0);stats.history=((stats.history<<1)|(y>0))&0xfffffff
        if stats.samples>=28 and not 4<=stats.history.bit_count()<=24:stats.population_violations+=1
        stats.peak_q=max(stats.peak_q,abs(q));stats.peak_e=max(stats.peak_e,abs(e));stats.excursion+=(abs(q)>2.)
        for j,z in enumerate(s):stats.peak[j]=max(stats.peak[j],abs(z))
    return bits,s

def main():
    ap=argparse.ArgumentParser(description=__doc__);ap.add_argument('--r13',type=Path,required=True);ap.add_argument('--unit',type=Path,required=True);ap.add_argument('--out',type=Path,required=True);ap.add_argument('--tier',choices=TIERS,action='append');ap.add_argument('--workers',type=int,choices=range(4),action='append');a=ap.parse_args();r=a.r13.resolve();unit=a.unit.resolve();out=a.out.resolve();sys.path.insert(0,str(r/'tools'));os.chdir(r)
    import numpy as np
    from qualify_r4 import State,Stats,backend,call,coeff,controller,load_candidate,CID
    from dead_end_oracle import advance
    lib,fn=backend(r/'build/libsdm7-r6-portable.so');row=load_candidate(CID);c=coeff(row);p=controller(row);receipts=[]
    tiers=list(dict.fromkeys(a.tier or TIERS));workers=list(dict.fromkeys(a.workers if a.workers is not None else range(4)))
    manifest=dict(unit_sha256=hashlib.sha256(unit.read_bytes()).hexdigest(),oracle_sha256=hashlib.sha256((r/'build/libsdm7-r6-portable.so').read_bytes()).hexdigest(),controller=CID,tiers=tiers,workers=workers,selected=189*len(tiers)*len(workers),rows=receipts,status='running')
    atomic_json(out,manifest)
    with tempfile.TemporaryDirectory(prefix='sdm7-tail-') as tmp:
        d=Path(tmp);inp=d/'input.bin';dst=d/'out.bin'
        for prefix in (0,64,128):
            for rem in range(1,64):
                n=prefix+rem;x=np.array([.25*math.sin(i*.017) for i in range(n)],dtype=np.float64);s=State();st=Stats();before=b''
                if prefix:
                    rc,y=call(fn,c,p,s,st,prefix,x,0.,True);assert rc==0 and st.samples==prefix;before=y.tobytes()
                bits,final=tail(row,x[prefix:],s.s,st,advance);s.s[:]=final
                expected=before+np.array(bits,dtype=np.int8).tobytes()+bytes(s)+bytes(st);x.tofile(inp)
                for tier in tiers:
                    for w in workers:
                        dst.unlink(missing_ok=True)
                        rec=dict(prefix=prefix,tail=rem,tier=tier,workers=w,expected_sha256=hashlib.sha256(expected).hexdigest(),input_sha256=hashlib.sha256(x.tobytes()).hexdigest())
                        try:
                            run=subprocess.run([str(unit),str(inp),str(dst),str(w),'1'],env={**os.environ,'SOX_DSD_SDM7_BACKEND':tier},capture_output=True,text=True,timeout=60)
                            actual=dst.read_bytes() if run.returncode==0 and dst.is_file() else None
                            diag=EXECUTION.fullmatch(run.stderr.strip());match=actual==expected
                            status='failed'
                            if match and diag:
                                t,request,lo,hi,calls,samples=diag.groups();request,lo,hi,calls,samples=map(int,(request,lo,hi,calls,samples))
                                want_calls=int(prefix>=128);want=w if tier == 'avx512' and want_calls else 0
                                if t==tier and request==w and samples==n and calls==want_calls and 0<=lo<=hi<=want:
                                    status='passed' if lo==hi==want else 'shortfall'
                            rec.update(returncode=run.returncode,stderr=run.stderr.strip(),sha256=hashlib.sha256(actual).hexdigest() if actual is not None else None,match=match,status=status)
                        except (subprocess.TimeoutExpired,KeyboardInterrupt) as exc:
                            rec.update(returncode=None,stderr=type(exc).__name__,sha256=None,match=False,status='interrupted')
                            receipts.append(rec);manifest['status']='interrupted';atomic_json(out,manifest);raise
                        receipts.append(rec);print(status.upper(),tier,w,prefix,rem,flush=True)
                atomic_json(out,manifest)
    counts={status:sum(row['status']==status for row in receipts) for status in ('passed','failed','shortfall','interrupted')}
    manifest.update(coverage=counts,status='passed' if counts['passed']==manifest['selected'] else 'incomplete')
    atomic_json(out,manifest);print(counts,flush=True)
    return 0 if manifest['status']=='passed' else 1 if counts['failed'] else 2
if __name__=='__main__':sys.exit(main())
