#!/usr/bin/env python3
"""File-level SDM-12 selection, ownership, headroom and container acceptance."""
import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import struct
import signal
import time
import subprocess
import tempfile
import wave
from test_cli_usability import payload_dsf


def require(value, why):
    if not value:
        raise AssertionError(why)


def check_pcm_worker_admission(exe, source, directory):
    """Explicit workers require an SDM-12 graph, even on PCM-only routes."""
    diagnostic='--sdm12-workers requires the SDM-12 encoder'
    sentinel=b'Existing destination must survive rejected routing.\n'
    rows=[]
    for precision in (None,'auto','32','64'):
        opts=() if precision is None else ('--precision',precision)
        for workers in range(4):
            for existing in (False,True):
                for plan_only in (False,True):
                    label=f'{precision}-{workers}-{existing}-{plan_only}'
                    dst=directory/f'pcm-worker-{label}.wav'
                    if existing:
                        dst.write_bytes(sentinel)
                        before=dst.stat()
                    p=subprocess.run([str(exe),*opts,
                        *(('--plan',) if plan_only else ()),
                        '--sdm12-workers',str(workers),str(source),str(dst)],
                        capture_output=True,text=True,timeout=120)
                    if existing and dst.exists():
                        after=dst.stat()
                        preserved=(dst.read_bytes()==sentinel and
                            (after.st_dev,after.st_ino,after.st_size,after.st_mtime_ns)==
                            (before.st_dev,before.st_ino,before.st_size,before.st_mtime_ns))
                    else:
                        preserved=not existing and not dst.exists()
                    rows.append({'precision':precision or 'omitted','workers':workers,
                        'plan_only':plan_only,'existing':existing,'exit':p.returncode,
                        'destination_preserved':preserved,'stderr':p.stderr,
                        'pass':p.returncode!=0 and diagnostic in p.stderr and preserved})
    failures=[r for r in rows if not r['pass']]
    require(not failures,('PCM-only worker admission',failures))
    print(f'PASS PCM-only worker admission: {len(rows)} plan/execution and destination controls')
    return rows


def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--sox', type=Path, required=True)
    ap.add_argument('--out', type=Path)
    a=ap.parse_args(); exe=a.sox.resolve(); results={}
    with tempfile.TemporaryDirectory(prefix='sox-sdm12-') as tmp:
        d=Path(tmp)
        def run(*args,ok=True,extra=None,cpus=None):
            p=subprocess.run([str(exe),*map(str,args)],capture_output=True,text=True,timeout=120,env={**os.environ,'OMP_NUM_THREADS':'2','OMP_PROC_BIND':'false',**(extra or {})},
                             preexec_fn=(lambda: os.sched_setaffinity(0,cpus)) if cpus is not None else None)
            require((p.returncode==0)==ok,(args,p.returncode,p.stderr[-1200:]))
            return p
        def wav(path,channels,frames):
            with wave.open(str(path),'wb') as f:
                f.setnchannels(len(channels));f.setsampwidth(2);f.setframerate(44100)
                f.writeframes(b''.join(struct.pack('<h',round(32767*fn(i))) for i in range(frames) for fn in channels))
        left=lambda i:.44*math.sin(i*2*math.pi*997/44100)
        right=lambda i:.28*math.sin(i*2*math.pi*1531/44100)
        n=2051; frames=n*64
        wav(d/'st.wav',(left,right),n);wav(d/'l.wav',(left,),n);wav(d/'r.wav',(right,),n)
        results['pcm_worker_admission']=check_pcm_worker_admission(exe,d/'l.wav',d)
        def encode(name,src='st.wav',flags=(),suffix='dsf',extra=None):
            path=d/f'{name}.{suffix}'; rep=d/f'{name}.json'
            run(*flags,'--report',rep,d/src,'-r','dsd64',path,extra=extra)
            j=json.loads(rep.read_text()); require(j['status']=='complete',(name,j))
            require(int(j['output']['native_completed_frames'])==frames,(name,'frame count'))
            return path,j['processing']['encoder']
        flags=('--encode','sdm12')
        baseline,rows=encode('st',flags=flags)
        ref=payload_dsf(baseline,2,frames)
        require(all(r['profile_id']=='encode.sdm12.v1.dsd64' and r['clip_ceiling_applied']==.5 and r['headroom_applied_db']==0 and r['sdm12_status']==0 for r in rows),rows)
        require(len(rows)==2 and rows[0]['sdm12_controller'].startswith('dfeb6e98b0c3'),rows)
        require(all(r['sdm12_workers_requested']==3 for r in rows),rows)
        plan=json.loads(run('--plan',*flags,d/'st.wav','-r','dsd64',d/'p.dsf').stdout)
        require(plan['executable'] and plan['encoder']['qualified'] is False and
                plan['encoder']['warning_clip_ceiling']==.5 and
                plan['encoder']['planned_linear_gain']==1 and
                plan['policy']['sdm12_workers_requested']==3,plan)
        results['default_plan']=plan
        results['stereo_payload_sha256']=[hashlib.sha256(c).hexdigest() for c in ref]
        for k,src in enumerate(('l.wav','r.wav')):
            p,_=encode('mono'+str(k),src,flags=flags)
            require(payload_dsf(p,1,frames)[0]==ref[k],('stereo independent',k))
        for w in range(4):
            for buf in (1024,65536):
                p,enc=encode(f'w{w}-b{buf}',flags=(*flags,'--multi-threaded','--buffer',buf,'--sdm12-workers',w))
                require(payload_dsf(p,2,frames)==ref,('worker/buffer parity',w,buf))
                require(all(r['sdm12_workers_requested']==w and 0<=r['sdm12_workers_min']<=r['sdm12_workers_max']<=w for r in enc),enc)
                results[f'w{w}-b{buf}']=enc
        # Six independently modulated channels, including concurrent flows.
        channels=tuple((lambda i,k=k: (.18+.03*k)*math.sin(2*math.pi*(701+137*k)*i/44100)) for k in range(6))
        wav(d/'six.wav',channels,n)
        p,enc=encode('six','six.wav',flags=(*flags,'--multi-threaded','--dsd-layout','FL,FR,FC,LFE,BL,BR'))
        six=payload_dsf(p,6,frames)
        require(len(enc)==6,enc)
        for k,fn in enumerate(channels):
            wav(d/f'six-mono{k}.wav',(fn,),n)
            p,_=encode(f'six-ref{k}',f'six-mono{k}.wav',flags=(*flags,'--sdm12-workers',0))
            require(payload_dsf(p,1,frames)[0]==six[k],('six-channel independence',k))
        results['six_payload_sha256']=[hashlib.sha256(c).hexdigest() for c in six]
        # Restricted physical mask: warning once per channel, default and explicit
        # requests; no warning for serial requests or intentionally short tails.
        if hasattr(os,'sched_getaffinity'):
            cpus={min(os.sched_getaffinity(0))}
            import re
            for w in (None,0,1,3):
                extra=() if w is None else ('--sdm12-workers',w)
                p=run(*flags,*extra,'--report',d/'restricted.json',d/'st.wav','-r','dsd64',d/'restricted.dsf',cpus=cpus)
                j=json.loads((d/'restricted.json').read_text())['processing']['encoder']
                require(payload_dsf(d/'restricted.dsf',2,frames)==ref,('restricted parity',w))
                warnings=re.findall(r'SDM-12 channel (\d+): workers requested (\d+), effective (\d+) \(minimum over eligible calls\): ([^\n]+)',p.stderr)
                requested=3 if w is None else w
                require(len(warnings)==(2 if requested else 0),p.stderr)
                require(all(r['sdm12_workers_requested']==requested and r['sdm12_workers_min']==0 and int(r['sdm12_worker_calls'])>0 for r in j),j)
                if requested: require(sorted((int(c),int(q),int(e)) for c,q,e,_ in warnings)==[(1,requested,0),(2,requested,0)],warnings)
                results[f'restricted-{w}']={'workers':j,'warnings':warnings,'stderr':p.stderr}
            wav(d/'tiny.wav',(left,),7)
            p=run(*flags,'--report',d/'tiny.json',d/'tiny.wav','-r','dsd64',d/'tiny.dsf',cpus=cpus)
            require('workers requested' not in p.stderr,p.stderr)
            require(int(json.loads((d/'tiny.json').read_text())['processing']['encoder'][0]['sdm12_worker_calls'])==0,p.stderr)
            results['short_tail_no_warning']=True
        else: results['restricted_affinity']='not done: no sched_getaffinity'
        p,_=encode('exact',flags=('--encode','encode.sdm12.v1.dsd64'))
        require(payload_dsf(p,2,frames)==ref,'versioned ID changed bits')
        p,_=encode('dff',flags=flags,suffix='dff')
        run(p,d/'dff-repack.dsf');require(payload_dsf(d/'dff-repack.dsf',2,frames)==ref,'DSF/DFF encode mismatch')
        # Explicit composite effect agrees with implicit routing.
        run(d/'st.wav','-r','dsd64',d/'effect.dsf','pcmdsd','-p','sdm12','dsd64')
        require(payload_dsf(d/'effect.dsf',2,frames)==ref,'explicit composite mismatch')
        for rate in (64,128,256,512,1024):
            exact={64:'encode.mastering.v3.dsd64',128:'encode.mastering.v3.dsd128',256:'encode.mastering.v4.dsd256',512:'encode.mastering.v3.dsd512',1024:'encode.mastering.v2.dsd1024'}[rate]
            variants=['default','mastering',exact]+(['sdm8'] if rate<=128 else [])
            expected=json.loads(run('--plan',d/'st.wav','-r',f'dsd{rate}',d/'p.dsf').stdout)['encoder']['id']
            for name in variants:
                j=json.loads(run('--plan','--encode',name,d/'st.wav','-r',f'dsd{rate}',d/'p.dsf').stdout)
                require(j['encoder']['id']==expected,(rate,name,j['encoder']))
            if rate!=64:
                for name in ('sdm12','encode.sdm12.v1.dsd64'):
                    p=run('--encode',name,d/'st.wav','-r',f'dsd{rate}',d/'invalid.dsf',ok=False)
                    require('DSD64' in p.stderr and not (d/'invalid.dsf').exists(),p.stderr)
            if rate>128:
                p=run('--encode','sdm8',d/'st.wav','-r',f'dsd{rate}',d/'invalid.dsf',ok=False)
                require('DSD64' in p.stderr and 'DSD128' in p.stderr,p.stderr)
        for name in ('legacy','experimental'):
            run('--encode',name,d/'st.wav','-r','dsd64',d/'invalid.dsf',ok=False)
            run(d/'st.wav','-r','dsd64',d/'invalid.dsf','pcmdsd','-p',name,'dsd64',ok=False)
        p=run('--encode',ok=False)
        require(all(s in p.stderr for s in ('default','mastering','sdm8','sdm12','encode.mastering.v3.dsd64','encode.mastering.v3.dsd128','encode.mastering.v1.dsd256','encode.mastering.v4.dsd256','encode.mastering.v2.dsd512','encode.mastering.v3.dsd512','encode.mastering.v2.dsd1024','encode.sdm12.v1.dsd64')),p.stderr)
        results['bare_encode']=p.stderr
        for opts in ((),flags):
            p=run(*opts,d/'st.wav','-r','dsd128',d/'invalid.dsf','pcmdsd','-p','sdm12','dsd128',ok=False)
            require('supports DSD64' in p.stderr and 'conflicting' not in p.stderr,p.stderr)
            require(('--encode' if opts else 'pcmdsd -p') in p.stderr,p.stderr)
        p=run(*flags,d/'st.wav','-r','dsd64',d/'invalid.dsf','pcmdsd','-p','sdm8','dsd64',ok=False)
        require('conflicting' in p.stderr,p.stderr)
        for flag in ('-1','4','auto','1.0'):
            run(*flags,'--sdm12-workers',flag,d/'st.wav','-r','dsd64',d/'invalid.dsf',ok=False)
        run('--sdm12-workers','1',d/'st.wav','-r','dsd64',d/'invalid.dsf',ok=False)
        run(*flags,d/'st.wav',d/'invalid.wav',ok=False)
        # Existing default aliases and the low-level paths remain distinct.
        default,_=encode('default')
        for name in ('default','mastering','sdm8','encode.mastering.v3.dsd64'):
            p,_=encode('alias-'+name,flags=('--encode',name))
            require(p.read_bytes()==default.read_bytes(),('default bytes',name))
        for effect in (('sdm','-f','sdm-8'),('dither','-p','1')):
            j=json.loads(run('--plan',d/'st.wav','-r','dsd64',d/'p.dsf','rate','-v','2822400',*effect).stdout)
            require(j['encoder']['id'].startswith('encode.legacy.'),(effect,j['encoder']))
            run(d/'st.wav','-r','dsd64',d/('legacy-'+effect[0]+'.dsf'),'rate','-v','2822400',*effect)
        # Headroom: quiet input is unchanged by explicit unity or auto scan.
        for name,mode in [('unity',('--headroom','0')),('auto',('--auto-headroom',))]:
            p,enc=encode(name,flags=(*flags,*mode));require(payload_dsf(p,2,frames)==ref,(name,enc))
        p,enc=encode('cut',flags=(*flags,'--headroom','2'))
        require(all(abs(r['headroom_applied_db']-2)<1e-10 for r in enc) and payload_dsf(p,2,frames)!=ref,enc)
        phase=.6; g=.99/max(abs(math.sin(math.pi*i/2+phase)) for i in range(4))
        wav(d/'hot.wav',(lambda i:g*math.sin(math.pi*i/2+phase),right),n)
        p,enc=encode('hot','hot.wav',flags=flags)
        require(int(enc[0]['clipped_interpolated_samples'])>0,enc)
        run(*flags,'--dsd-clip','error',d/'hot.wav','-r','dsd64',d/'strict.dsf',ok=False)
        require(not (d/'strict.dsf').exists(),'failed strict output retained')
        p,enc=encode('hot-auto','hot.wav',flags=(*flags,'--dsd-clip','error','--auto-headroom'))
        require(enc[0]['headroom_applied_db']>0 and enc[0]['headroom_applied_db']==enc[1]['headroom_applied_db'],enc)
        results['hot_auto']=enc
        # A short forced-scalar CLI job must equal the full backend. Short
        # input keeps this practical on hardware without SIMD.
        wav(d/'short.wav',(left,),7)
        for name,extra in [('scalar',{'SOX_DSD_SDM12_BACKEND':'scalar'}),('native',{})]:
            run(*flags,d/'short.wav','-r','dsd64',d/(name+'.dsf'),extra=extra)
        require((d/'scalar.dsf').read_bytes()==(d/'native.dsf').read_bytes(),'forced scalar CLI parity')
        # Cancel only after the writer exists and the process is demonstrably
        # still running. The long job cannot finish during this handshake.
        with wave.open(str(d/'st.wav'),'rb') as f:
            fmt=f.getparams(); chunk=f.readframes(n)
        with wave.open(str(d/'cancel.wav'),'wb') as f:
            f.setparams(fmt); f.writeframes(chunk*256)
        cancelled=d/'cancelled.dsf'; report=d/'cancelled.json'
        args=[str(exe),'--multi-threaded',*flags,'--sdm12-workers','3','--report',str(report),str(d/'cancel.wav'),'-r','dsd64',str(cancelled)]
        proc=subprocess.Popen(args,stdout=subprocess.PIPE,stderr=subprocess.PIPE,env={**os.environ,'OMP_NUM_THREADS':'2'})
        try:
            deadline=time.monotonic()+20
            while not cancelled.exists() and proc.poll() is None and time.monotonic()<deadline:
                time.sleep(.01)
            require(cancelled.exists() and proc.poll() is None,'cancellation handshake failed')
            time.sleep(.12);proc.send_signal(signal.SIGINT)
            _,stderr=proc.communicate(timeout=30)
            require(proc.returncode!=0 and not cancelled.exists(),('cancel cleanup',proc.returncode,stderr[-500:]))
            require(json.loads(report.read_text())['status']=='cancelled','cancel report')
            results['cancelled']=True
        finally:
            if proc.poll() is None:proc.kill();proc.communicate()

    if a.out:a.out.write_text(json.dumps(results,indent=2)+'\n')
    print('PASS SDM-12 CLI profile, all workers/buffers, stereo/mono, DSF/DFF, level and negative controls')

if __name__=='__main__':main()
