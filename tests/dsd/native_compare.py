#!/usr/bin/env python3
"""Compare exact admitted words with independently built reference and candidate.
Capture patches are applied only to disposable builds. Retain digests, never samples.
"""
import argparse,csv,filecmp,hashlib,math,os,pathlib,re,shlex,subprocess,tempfile
from fractions import Fraction
import numpy as np

def sha(p):
    with open(p,'rb') as f:return hashlib.file_digest(f,'sha256').hexdigest()

def cmp(a,b,bound):
    aa=np.memmap(a,dtype=np.uint64,mode='r');bb=np.memmap(b,dtype=np.uint64,mode='r')
    n,m=len(aa),len(bb);first=last=None;changed=interior=0
    for i in range(0,min(n,m),1048576):
        end=min(n,m,i+1048576)
        delta=np.flatnonzero(aa[i:end]!=bb[i:end])+i
        if len(delta):
            first=int(delta[0]) if first is None else first;last=int(delta[-1]);changed+=len(delta)
            if bound is not None:interior+=int(np.count_nonzero((delta>=bound)&(delta<n-bound)))
    return [n,m,sha(a),sha(b),changed,first,last,interior if bound is not None else 'no bound']

def edge_bound(case,stderr,edge):
    if '.transcode-' not in case:return 0,'pure encode'
    source,precision=case.split('.transcode-');rate=88200 if '.dsd64' in source else 352800
    x=edge.get(f'{source}.decode-{rate}.{precision.split(".")[-1]}')
    if not x:return None,'no bound: no FINAL_EDGE row'
    pat=r'rate: fir_len=(\d+) dft_length=\d+ Fp=\S+ Fs=\S+ Fn=\S+ att=\S+ (\d+)/(\d+)'
    stages=[tuple(map(int,t)) for t in re.findall(pat,stderr)]
    ratio=Fraction(11289600,rate);current=Fraction(1);support=Fraction(0);used=[]
    for taps,l,m in stages:
        support+=Fraction(taps,l)/current;current*=Fraction(l,m);used.append((taps,l,m))
        if current==ratio:break
    if current!=ratio:return None,'no bound: unrecognized SRC log'
    return math.ceil((int(x['edge_extent_output'])+support)*ratio)+117*32,f'FINAL_EDGE {x["edge_extent_output"]}; stages={used}; working taps=117; ratio={ratio}'

def one(args,cmd,variables,tree,mode,d,verbose=True,retain=False):
    cap=d/(tree+mode);out=d/((tree+mode+'.dsf') if retain else 'OUTPUT.dsf');out.unlink(missing_ok=True)
    env={k:v for k,v in os.environ.items() if not re.match(r'^(SOX_|LSX_|OMP_|GOMP_|KMP_|GLIBC_TUNABLES$|P73_NATIVE_CAPTURE$)',k)}
    env.update(LC_ALL='C',TZ='UTC',OMP_NUM_THREADS='1',OMP_WAIT_POLICY='PASSIVE',OMP_DYNAMIC='FALSE')
    if variables!='-':
        for v in shlex.split(variables): k,v=v.split('=',1);env[k]=v
    if verbose:env['P73_NATIVE_CAPTURE']=str(cap)
    if mode=='noFMA':env['GLIBC_TUNABLES']='glibc.cpu.hwcaps=-AVX2,-FMA'
    argv=[str(args.runner/'inputs/harness/inputs'/x.split('/harness/inputs/')[1]) if '/harness/inputs/' in x else str(out) if x=='OUTPUT.dsf' else x for x in shlex.split(cmd)]
    binary=args.reference if tree=='r15' else args.head
    try:r=subprocess.run([str(binary),*(['-V4'] if verbose else []),*argv],env=env,capture_output=True,timeout=args.timeout)
    except subprocess.TimeoutExpired:return ('timeout',{},'', '',('-', '-'))
    stderr=r.stderr.decode(errors='replace')
    ids=set(re.findall(r'P73-CAPTURE profile=(\S+)',stderr))
    files={f.name.rsplit('.',1)[1]:f for f in d.glob(cap.name+'.*') if f.name.rsplit('.',1)[1].isdigit()}
    digests=(sha(out) if out.exists() else '-',hashlib.sha256(r.stderr).hexdigest())
    if not retain:out.unlink(missing_ok=True)
    return r.returncode,files,','.join(sorted(ids)),stderr,digests

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for name in ('runner','reference','head','edge','prior','scratch','output-dir'):p.add_argument('--'+name,type=pathlib.Path,required=True)
    p.add_argument('--case',action='append',default=[],help='limit to exact case name(s) within scope');p.add_argument('--timeout',type=int,default=600);p.add_argument('--scope',choices=['remaining','previous','all'],default='remaining')
    args=p.parse_args();args.output_dir.mkdir(parents=True,exist_ok=True)
    if args.timeout<=0:p.error('--timeout must be positive')
    fail=0;ran=set()
    args.reference=args.reference.resolve();args.head=args.head.resolve();args.runner=args.runner.resolve()
    edge={r['case']:r for r in csv.DictReader(args.edge.open(),delimiter='\t')}
    prior={r['case']:r['status'] for r in csv.DictReader(args.prior.open(),delimiter='\t')}
    base=args.runner/'inputs/original-t2'
    with (args.output_dir/'NATIVE_COMPARE.tsv').open('w') as f,(args.output_dir/'OUTPUT_COMPARE.tsv').open('w') as of,(args.output_dir/'PROPOSED_CHANGES.tsv').open('w') as pf:
        w=csv.writer(f,delimiter='\t');ow=csv.writer(of,delimiter='\t');pw=csv.writer(pf,delimiter='\t')
        w.writerow(['case','status','channel','r15_id','head_id','r15_rc','head_rc','head_nofma_rc','bound','bound_detail','r15_count','head_count','r15_capture','head_capture','changed','first','last','interior','head_nofma_count','head_nofma_capture','host_nofma_changed'])
        ow.writerow(['case','r15_rc','r15_output','head_rc','head_output','head_nofma_rc','head_nofma_output','result'])
        pw.writerow(['case','old_rc','old_output','old_stderr','new_rc','new_output','new_stderr','status'])
        for line in (base/'cases.tsv').read_text().splitlines():
            c,v,a=line.split('\t',2)
            if args.case and c not in args.case:continue
            status=prior.get(c)
            if not status or status.startswith('not covered'):continue
            remaining=status=='not run (session budget)' and '.dsd512.' not in c
            repack=status=='capture/run failed' and '.dsd256.transcode-dsd256.' in c
            if args.scope=='remaining' and not (remaining or repack):continue
            if args.scope=='previous' and status not in ('PASS','DEFECT'):continue
            old=(base/'noavx2fma'/(c+'.res')).read_text().strip().split('\t')[2:5]
            if old[0]!='0':continue
            print(c,flush=True);ran.add(c)
            with tempfile.TemporaryDirectory(prefix='native-',dir=args.scratch) as td:
                d=pathlib.Path(td)
                rr,rf,ri,rs,rd=one(args,a,v,'r15','noFMA',d,retain=repack)
                hr,hf,hi,hs,hd=one(args,a,v,'buildsrc','host',d,retain=repack)
                if repack:
                    nr,nf,ni,ns,nd=one(args,a,v,'buildsrc','noFMA',d,retain=True)
                    same=(rr==hr==nr==0 and not (rf or hf or nf) and rd[0]==hd[0]==nd[0] and rd[0]!='-' and all(filecmp.cmp(d/'r15noFMA.dsf',d/name,shallow=False) for name in ('buildsrchost.dsf','buildsrcnoFMA.dsf')))
                    verdict='SAME DSF' if same else 'DEFECT'
                    w.writerow([c,verdict,'',ri,hi,rr,hr,nr])
                elif rr!=0 or hr!=0 or ri!=hi or not ri or set(rf)!=set(hf) or not rf:
                    verdict='route differs, not compared' if ri!=hi else 'capture/run failed'
                    w.writerow([c,verdict,'',ri,hi,rr,hr])
                    nr,nd='not run',('-','-')
                else:
                    b,why=edge_bound(c,hs,edge)
                    rows={ch:cmp(rf[ch],hf[ch],b) for ch in sorted(rf)}
                    for file in rf.values():file.unlink()
                    nr,nf,ni,ns,nd=one(args,a,v,'buildsrc','noFMA',d)
                    checks=[]
                    for ch,r in rows.items():
                        if nr==0 and ch in nf and ni==hi:
                            z=cmp(hf[ch],nf[ch],0)
                            verdict='PASS' if r[0]==r[1] and z[0]==z[1] and z[4]==0 and (r[7]==0 or r[4]==0) else 'DIFFER/no bound' if b is None else 'DEFECT'
                            w.writerow([c,verdict,ch,ri,hi,rr,hr,nr,b,why,*r,z[1],z[3],z[4]])
                        else:
                            verdict='noFMA capture failed';w.writerow([c,verdict,ch,ri,hi,rr,hr,nr,b,why,*r])
                        checks.append(verdict)
                    verdict='PASS' if all(x=='PASS' for x in checks) else ';'.join(sorted(set(checks)))
                ow.writerow([c,rr,rd[0],hr,hd[0],nr,nd[0],verdict])
                if verdict not in ('PASS','SAME DSF'):fail+=1
                # Compare exact ordinary invocation tuples, not -V4 diagnostics.
                if str(hr)!=old[0] or hd[0]!=old[1]:
                    rc,_,_,_,dg=one(args,a,v,'buildsrc','noFMA',d,False)
                    if [str(rc),*dg]!=old:pw.writerow([c,*old,rc,*dg,'proposed only; owner review'])
                f.flush();of.flush();pf.flush()

    if not ran or set(args.case)-ran:raise SystemExit('requested scope/case did not run: '+str(set(args.case)-ran))
    return int(bool(fail))

if __name__=='__main__':raise SystemExit(main())
