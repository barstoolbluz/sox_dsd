#!/usr/bin/env python3
"""SDM-12 native binary64 selection, replay and worker parity."""
import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import struct
import subprocess
import tempfile
import wave


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--sox', type=Path, required=True)
    ap.add_argument('--out', type=Path)
    a = ap.parse_args()
    exe = a.sox.resolve()
    results = {}
    with tempfile.TemporaryDirectory(prefix='sdm12-f64-') as tmp:
        d = Path(tmp)
        def run(*args, ok=True, cpus=None):
            p = subprocess.run([str(exe), '--precision', '64', *map(str, args)],
                capture_output=True, text=True, timeout=120,
                env={**os.environ, 'OMP_PROC_BIND':'false'},
                preexec_fn=(lambda: os.sched_setaffinity(0, cpus)) if cpus is not None else None)
            assert (p.returncode == 0) == ok, (args, p.returncode, p.stderr[-1000:])
            return p
        src = d/'st.wav'
        with wave.open(str(src), 'wb') as w:
            w.setnchannels(2); w.setsampwidth(2); w.setframerate(44100)
            w.writeframes(b''.join(struct.pack('<h', round(14000*math.sin(2*math.pi*i*f/44100)))
                for i in range(2051) for f in (997,1531)))
        def plan(selector, rate, ok=True):
            flags = [] if selector is None else ['--encode',selector]
            p = run('--plan', *flags, src, '-r', rate, d/'p.dsf', ok=ok)
            return json.loads(p.stdout) if ok else p.stderr
        for rate in ('dsd64','dsd128'):
            for selector in (None,'default','mastering','sdm8',f'encode.mastering.v3.{rate}'):
                p = plan(selector, rate)
                assert p['encoder']['id'] == f'encode.mastering.v3.{rate}', p
                assert p['precision']['actual_route'] == 'native-binary64-encode', p
        for selector in ('sdm12','encode.sdm12.v1.dsd64'):
            p = plan(selector,'dsd64')
            assert p['encoder']['id']=='encode.sdm12.v1.dsd64' and p['encoder']['qualified'] is False, p
            assert p['precision']['actual_route']=='native-binary64-encode' and p['encoder']['planned_linear_gain']==1, p
            assert p['policy']['sdm12_workers_requested']==3, p
        for selector,rate in [('sdm12','dsd128'),('sdm8','dsd256'),('legacy','dsd64'),('experimental','dsd64')]:
            plan(selector,rate,ok=False)
        # Owner 2026-12-24: the binary64 encoder gate no longer omits DSD512;
        # the default DSD512 modulator now runs on the native binary64 route.
        p512=plan(None,'dsd512')
        assert p512['encoder']['id']=='encode.mastering.v2.dsd512' and \
            p512['precision']['actual_route']=='native-binary64-encode', p512
        run(src,'-r','dsd512',d/'dsd512.dsf')
        assert (d/'dsd512.dsf').stat().st_size > 0
        run('--encode','encode.mastering.v1.dsd256',src,'-r','dsd256',d/'refused.dsf',ok=False)
        assert not (d/'refused.dsf').exists()
        r5=plan('mastering','dsd256')
        assert r5['encoder']['id']=='encode.mastering.v4.dsd256' and r5['precision']['actual_route']=='native-binary64-encode',r5
        def encode(name, source=src, flags=(), cpus=None, route='native-binary64-encode'):
            out,rep=d/(name+'.dsf'),d/(name+'.json')
            p=run('--encode','sdm12','--report',rep,*flags,source,'-r','dsd64',out,cpus=cpus)
            j=json.loads(rep.read_text()); rows=j['processing']['encoder']
            assert j['status']=='complete' and j['precision']['actual_route']==route,j
            assert len(rows)==2 and all(r['profile_id']=='encode.sdm12.v1.dsd64' and r['qualified'] is False and
                r['sdm12_status']==0 and r['coefficient_certificate_scope']=='shared-pcmdsd-front-end' for r in rows),rows
            results[name]={'sha256':hashlib.sha256(out.read_bytes()).hexdigest(),'rows':rows,'stderr':p.stderr}
            return out.read_bytes(),rows,p.stderr
        ref,rows,_=encode('default')
        assert all(r['sdm12_workers_requested']==3 and r['clip_ceiling_applied']==.5 and r['headroom_applied_db']==0 for r in rows),rows
        for w in range(4):
            data,rows,_=encode(f'w{w}',flags=('--sdm12-workers',w))
            assert data==ref and all(r['sdm12_workers_requested']==w for r in rows),w
        data,_,_=encode('thread-flag',flags=('--multi-threaded',))
        assert data==ref,'native64 channel mode flag changes bits'
        if hasattr(os,'sched_getaffinity'):
            cpus={min(os.sched_getaffinity(0))}
            data,rows,err=encode('restricted',cpus=cpus)
            assert data==ref and all(r['sdm12_workers_min']==0 for r in rows),rows
            assert err.count('encoding continues')==2,err
        data,_,_=encode('auto',flags=('--auto-headroom',))
        assert data==ref,'below-ceiling AUTO replay differs'
        # Exercise the independent transcode initializer and AUTO replay.
        dsd=d/'from128.dsf';run('--encode','sdm8',src,'-r','dsd128',dsd)
        data,_,_=encode('transcode',dsd,('--sdm12-workers',0),route='native-binary64-transcode')
        other,_,_=encode('transcode-auto',dsd,('--auto-headroom',),route='native-binary64-transcode')
        # Source is well below the common ceiling, so AUTO should be unity.
        assert data==other,'below-ceiling transcode AUTO replay differs'
    if a.out:
        a.out.write_text(json.dumps(results,indent=2,sort_keys=True)+'\n')
    print('PASS binary64 SDM-12 selection, worker/affinity parity, encode and transcode AUTO replay')


if __name__=='__main__': main()
