#!/usr/bin/env python3
"""Bounded native parity/benchmark against R10 fixtures and actual CLI throughput.
Every timed native block is verified by an independently compiled frozen scalar.
The production CLI runs compare identical output files; it is not a spectral meter.
"""
import argparse, hashlib, json, os, pathlib, platform, resource, statistics, subprocess, sys, time, wave
from collections import Counter
import numpy as np
from test_sdm1024_cli import BACKENDS, check_backend, check_selftest, check_report, require

def sha(p):
    h=hashlib.sha256()
    with open(p,'rb') as f:
        for x in iter(lambda:f.read(1<<20),b''):h.update(x)
    return h.hexdigest()

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--r10',type=pathlib.Path,required=True);p.add_argument('--unit',type=pathlib.Path,required=True);p.add_argument('--sox',type=pathlib.Path,required=True);p.add_argument('--out',type=pathlib.Path,required=True)
    p.add_argument('--seconds',type=float,default=.05);p.add_argument('--repeat',type=int,default=3);p.add_argument('--backends',nargs='+',choices=BACKENDS,help='explicitly requested tiers are mandatory; default probes all tiers and skips genuine platform unavailability');p.add_argument('--cpu',type=int)
    p.add_argument('--history-seconds',type=float,default=0,help='additional continuous paired stagger replay on auto tier')
    p.add_argument('--e2e-seconds',type=float,default=.1);a=p.parse_args()
    mandatory=set(a.backends) if a.backends is not None else {'portable','auto'}
    a.backends=list(a.backends) if a.backends is not None else list(BACKENDS)
    if a.seconds<=0 or a.repeat<1 or a.e2e_seconds<=0 or a.history_seconds<0 or len(set(a.backends))!=len(a.backends):p.error('invalid duration, repetitions or repeated backend')
    root=a.r10.resolve();unit=a.unit.resolve();sox=a.sox.resolve();out=a.out.resolve();out.mkdir(parents=True,exist_ok=False)
    if a.cpu is not None:os.sched_setaffinity(0,{a.cpu})
    sys.path.insert(0,str(root/'tools'));import qualify_opt as q
    # These source hashes bind the test oracle to the supplied archive. The
    # source and registry rows were verified separately when packaging.
    registry=q.BY['a2d3a44c9d11d956'];local=pathlib.Path(__file__).resolve().parents[2]/'src/sdm1024/selected-registry.json'
    require(json.loads(local.read_text())==[registry],'selected registry mismatch')
    for name in ('sdm.h','pair_ref.c'):
        require(sha(root/'src'/name)==sha(pathlib.Path(__file__).parent/'fixtures/sdm1024-oracle'/name),f'oracle source mismatch: {name}')
    result={'candidate':registry['id'],'unit_sha256':sha(unit),'sox_sha256':sha(sox),'registry_sha256':sha(root/'registry_r18.json'),'host':platform.uname()._asdict(),'cpu':a.cpu,'frames':round(a.seconds*q.FS),'repeat':a.repeat,'requested_backends':a.backends,'mandatory_backends':sorted(mandatory),'qualified_backends':[],'selftests':{},'native':[],'e2e':[],'skipped':[],'complete':False}
    def save():
        dest=out/'results.json';tmp=out/'results.tmp';tmp.write_text(json.dumps(result,indent=2,sort_keys=True)+'\n');tmp.replace(dest)
    save();backends=[];identities={}
    for b in a.backends:
        env={**os.environ,'SOX_DSD_SDM1024_BACKEND':b};t=subprocess.run([str(unit),'--self-test'],env=env,capture_output=True,text=True)
        (out/f'selftest-{b}.txt').write_text(t.stdout+t.stderr)
        selected=check_selftest(b,t)
        if selected is None:
            result['skipped'].append(b);save()
            require(b not in mandatory,f'mandatory backend {b} unavailable; not qualified')
            continue
        identities[b]=selected;result['selftests'][b]=selected;backends.append(b);save()
    require(backends,'no available execution tier')
    def tab(name,arr):
        path=out/f'{name}.f64';np.ascontiguousarray(arr,dtype=np.float64).tofile(path);return path
    def native(b,fixture,files,frames,rep):
        env={**os.environ,'SOX_DSD_SDM1024_BACKEND':b};cmd=[str(unit),'--history',str(frames),*map(str,files)]
        r=subprocess.run(cmd,env=env,capture_output=True,text=True)
        try:
            require(r.returncode==0,f'failed {b}/{fixture}/{len(files)}: {r.stderr}')
            v=json.loads(r.stdout);ch=len(files)
            require(v['frames']==frames and v['channels']==ch,f'incorrect native frames/channels: {v}')
            actual=check_backend(b,v['backend'],ch)
            require(b not in identities or actual==identities[b][ch],
                    f'backend mismatch: requested {b} ({ch}ch), self-test {identities.get(b)}, actual {actual}')
            require(len(v['terminal_state_hex'])==ch and all(v['terminal_state_hex']),f'missing terminal states: {v}')
            v.update(tier=b,fixture=fixture,repeat=rep,input_sha256=[sha(f) for f in files]);return v
        except Exception:
            (out/f'failed-{b}-{fixture}-{len(files)}-{rep}.txt').write_text(r.stdout+r.stderr)
            save();raise
    for f in q.CASES:
        x=q.stimulus(f);files=[tab('left',x),tab('right',q.stimulus('nearminus' if f=='plus' else 'minus' if f=='nearplus' else f) if f in ('plus','nearplus') else -np.roll(x,23))]
        # All 21 parity fixtures; benchmark repetitions only on principal 11.
        for ch in (1,2):
            reference=None
            for rep in range(a.repeat if f in q.run.PRINCIPAL else 1):
                for b in backends if rep%2==0 else reversed(backends):
                    r=native(b,f,files[:ch],result['frames'],rep)
                    if reference is None:reference=r['terminal_state_hex']
                    result['native'].append(r)
                    if r['terminal_state_hex']!=reference:
                        save();raise RuntimeError(f'terminal state mismatch: {f}/{b}/{ch}')
            save()
        print('PASS',f,flush=True)
    if a.history_seconds:
        files=[tab('left',q.stimulus('stagger')),tab('right',q.stimulus('stagger_neg'))]
        result['long_history']=native('auto','stagger+/-',files,round(a.history_seconds*q.FS),0);save()
    for ch in (1,2):
        src=out/f'input-{ch}.wav';n=round(a.e2e_seconds*44100);idx=np.arange(n,dtype=np.float64)
        pcm=np.array([np.rint(16000*np.sin(2*np.pi*(997+534*j)*idx/44100)) for j in range(ch)],dtype='<i2').T.copy()
        with wave.open(str(src),'wb') as w:w.setnchannels(ch);w.setsampwidth(2);w.setframerate(44100);w.writeframes(pcm.tobytes())
        # A default-matrix skip must also refuse the corresponding real CLI route.
        for b in result['skipped']:
            dest=out/'bench.dsf';report=out/'bench.json';dest.unlink(missing_ok=True);report.unlink(missing_ok=True)
            env={**os.environ,'SOX_DSD_SDM1024_BACKEND':b}
            r=subprocess.run([str(sox),'--precision','64','--report',str(report),str(src),'-r','dsd1024',str(dest)],env=env,capture_output=True,text=True)
            (out/f'skip-cli-{b}-{ch}.txt').write_text(r.stdout+r.stderr)
            require(r.returncode!=0 and not dest.exists(),f'backend {b} reported unavailable by native test but CLI did not refuse ({ch}ch)')
        expected=None
        for rep in range(a.repeat):
            for b in backends if rep%2==0 else reversed(backends):
                dest=out/'bench.dsf';report=out/'bench.json';dest.unlink(missing_ok=True);report.unlink(missing_ok=True)
                env={**os.environ,'SOX_DSD_SDM1024_BACKEND':b};u=resource.getrusage(resource.RUSAGE_CHILDREN);start=time.monotonic_ns()
                r=subprocess.run([str(sox),'--precision','64','--report',str(report),str(src),'-r','dsd1024',str(dest)],env=env,capture_output=True,text=True)
                wall=time.monotonic_ns()-start;v=resource.getrusage(resource.RUSAGE_CHILDREN);cpu=round((v.ru_utime+v.ru_stime-u.ru_utime-u.ru_stime)*1e9)
                try:
                    require(r.returncode==0,f'CLI failed {b}/{ch}/{rep}: {r.stderr}')
                    j=json.loads(report.read_text())
                    actual=check_report(j,n*1024,ch,b,expected=identities[b][ch])
                    digest=sha(dest);expected=expected or digest
                    require(digest==expected,f'CLI output mismatch: {b}/{ch}/{rep}')
                    result['e2e'].append({'tier':b,'channels':ch,'repeat':rep,'frames':n*1024,'cpu_ns':cpu,'wall_ns':wall,'sha256':digest,'backend':actual});save()
                except Exception:
                    (out/f'failed-cli-{b}-{ch}-{rep}.txt').write_text(r.stdout+r.stderr)
                    # Preserve the actual report and output in the fresh campaign directory.
                    raise
    expected_native=Counter((b,f,ch,rep) for b in backends for f in q.CASES for ch in (1,2)
                            for rep in range(a.repeat if f in q.run.PRINCIPAL else 1))
    actual_native=Counter((r['tier'],r['fixture'],r['channels'],r['repeat']) for r in result['native'])
    expected_e2e=Counter((b,ch,rep) for b in backends for ch in (1,2) for rep in range(a.repeat))
    actual_e2e=Counter((r['tier'],r['channels'],r['repeat']) for r in result['e2e'])
    require(actual_native==expected_native and actual_e2e==expected_e2e,'missing, duplicate or unexpected measurement rows')
    require(mandatory.issubset(backends),'mandatory execution tiers not qualified')
    require(not a.history_seconds or 'long_history' in result,'missing requested continuous replay')
    for path in ('left.f64','right.f64','bench.dsf','bench.json'): (out/path).unlink(missing_ok=True)
    result['qualified_backends']=backends;result['complete']=True;save()
    for ch in (1,2):
        for b in backends:
            worst=max(statistics.median(r['cpu_ns']/r['frames'] for r in result['native'] if r['tier']==b and r['channels']==ch and r['fixture']==f) for f in q.run.PRINCIPAL)
            rows=[r for r in result['e2e'] if r['tier']==b and r['channels']==ch];median=statistics.median(r['wall_ns']/r['frames'] for r in rows)
            print(f'{ch}ch {b}: native {worst:.3f} ns/frame ({1e9/q.FS/worst:.3f}x); CLI wall {median:.3f} ns/frame ({1e9/q.FS/median:.3f}x)')
if __name__=='__main__':main()
