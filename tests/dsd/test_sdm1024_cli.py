#!/usr/bin/env python3
"""Real CLI/format regression for the single binary64 DSD1024 controller."""
import argparse, hashlib, json, math, os, pathlib, struct, subprocess, tempfile, wave



BACKENDS = ('portable', 'avx', 'avx2', 'vl', 'fma', 'zmm', 'neon', 'auto')
AUTO_TIERS = ('portable', 'avx', 'avx2', 'vl', 'zmm')


def require(condition, message):
    if not condition:
        raise RuntimeError(message)


def check_backend(requested, actual, channels):
    prefix = 'sdm1024-pair-' if channels == 2 else 'sdm1024-'
    allowed = AUTO_TIERS if requested == 'auto' else (requested,)
    require(requested in BACKENDS and actual in [prefix + b for b in allowed],
            f'backend mismatch: requested {requested} ({channels}ch), actual {actual!r}')
    return actual


def check_selftest(requested, process):
    if process.returncode == 77:
        require(requested not in ('portable', 'auto') and
                process.stderr.strip() == f'SDM1024 backend unavailable: {requested}',
                f'invalid unavailable result for {requested}: {process.stderr}')
        return None
    require(process.returncode == 0, f'{requested} self-test failed: {process.stderr}')
    result = json.loads(process.stdout)
    require(result['status'] == 'pass', f'{requested} self-test status: {result}')
    mono = check_backend(requested, result['mono'], 1)
    pair = check_backend(requested, result['pair'], 2)
    require(pair == mono.replace('sdm1024-', 'sdm1024-pair-', 1),
            f'inconsistent mono/pair selection for {requested}: {result}')
    return {1: mono, 2: pair}


def check_report(r, n, channels, backend, route='native-binary64-encode', expected=None):
    require(r['status'] == 'complete', f'incomplete CLI report: {r["status"]}')
    p = r['precision']
    require(p['requested'] == '64' and p['actual_route'] == route and
            p['actual_pcm_engine'] == 'ieee754.binary64' and p['binary64_pcm_processing'] is True and not p['refused'],
            f'incorrect binary64 route: {p}')
    output = r['output']
    require(output['domain'] == 'DSD_NATIVE' and output['actual_rate_hz'] == 45158400 and
            int(output['frames_written']) == n and int(output['native_completed_frames']) == n and output['channels'] == channels,
            f'incorrect output frames/rate/channels: {output}')
    rows = r['processing']['encoder']
    require(len(rows) == channels, f'incorrect encoder row count: expected {channels}, actual {len(rows)}')
    identities = []
    for row in rows:
        require(row['profile_id'] == 'encode.sdm1024.v1.dsd1024' and
                row['sdm1024_candidate'] == 'a2d3a44c9d11d956' and row['qualified'] is False,
                f'incorrect controller/profile: {row}')
        require(row['sdm1024_status'] == 0 and row['clip_ceiling_applied'] is None and row['failure_code'] == 0 and
                int(row['recovery_entries']) == 0 and int(row['recovery_steps']) == 0, f'encoder failure/recovery: {row}')
        require(int(row['committed_native_frames']) == n and int(row['monitor']['frames']) == n,
                f'incorrect committed/monitor frames: expected {n}, actual {row}')
        actual = check_backend(backend, row['sdm_kernel_actual'], channels)
        require(expected is None or actual == expected,
                f'backend mismatch: requested {backend} ({channels}ch), self-test {expected}, actual {actual}')
        identities.append(actual)
    require(len(set(identities)) == 1, f'inconsistent channel backend identities: {identities}')
    return identities

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--sox',type=pathlib.Path,required=True)
    p.add_argument('--unit',type=pathlib.Path,required=True)
    p.add_argument('--baseline',type=pathlib.Path)
    a=p.parse_args(); sox=a.sox.resolve(); unit=a.unit.resolve()
    with tempfile.TemporaryDirectory(prefix='sdm1024-') as tmp:
        d=pathlib.Path(tmp); src=d/'source.wav'; out=d/'out.dsf'; report=d/'report.json'
        def wav(path,channels,rate,n,peak=.4):
            with wave.open(str(path),'wb') as w:
                w.setnchannels(channels);w.setsampwidth(2);w.setframerate(rate)
                w.writeframes(b''.join(struct.pack('<h',round(32767*peak*math.sin(i*(.07+.14*j)))) for i in range(n) for j in range(channels)))
        wav(src,2,48000,23)
        def run(*args,backend='portable',ok=True,source=src,rate='dsd1024',suffix='.dsf',exe=sox,effects=()):
            out=d/('out'+suffix);out.unlink(missing_ok=True);report.unlink(missing_ok=True)
            q=subprocess.run([str(exe),*args,'--report',str(report),str(source),'-r',rate,str(out),*effects],
                env={**os.environ,'SOX_DSD_SDM1024_BACKEND':backend,'OMP_NUM_THREADS':'2'},capture_output=True,text=True,timeout=120)
            assert (q.returncode==0)==ok,(args,backend,q.returncode,q.stderr)
            if not ok:
                assert not out.exists(),(q.stderr,out);return q,None,None
            return q,json.loads(report.read_text()),out.read_bytes()
        def check(r,n=21638,channels=2,backend='portable',route='native-binary64-encode',expected=None):
            return check_report(r,n,channels,backend,route,expected)
        # DSF supports partial final bytes and logical frame count. DFF stores
        # byte-aligned frames; use a 44.1 kHz fixture for cross-container parity.
        mono=d/'mono.wav';wav(mono,1,48000,23)
        refs={}
        for backend in BACKENDS:
            env={**os.environ,'SOX_DSD_SDM1024_BACKEND':backend}
            q=subprocess.run([str(unit),'--self-test'],env=env,capture_output=True,text=True,timeout=120)
            identities=check_selftest(backend,q)
            if identities is None:
                for source in (mono,src):
                    run('--precision','64',backend=backend,source=source,ok=False)
                print('SKIP unavailable',backend,flush=True);continue
            for ch,source in ((1,mono),(2,src)):
                _,r,b=run('--precision','64',backend=backend,source=source)
                check(r,channels=ch,backend=backend,expected=identities[ch])
                if ch not in refs:refs[ch]=b
                assert b==refs[ch],(backend,ch)
            print('PASS',backend,q.stdout.strip(),flush=True)
        ref=refs[2]
        # Exercise all equivalent alias directions, including independent exact pins.
        aliases=('default','mastering','sdm1024','encode.sdm1024.v1.dsd1024')
        historical='encode.mastering.v2.dsd1024'
        for local in aliases:
            _,r,b=run('--precision','64',effects=('pcmdsd','-p',local,'dsd1024'))
            check(r);assert b==ref,local
            for glob in aliases:
                _,r,b=run('--precision','64','--encode',glob,effects=('pcmdsd','-p',local,'dsd1024'))
                check(r);assert b==ref,(glob,local)
            for glob,loc in ((historical,local),(local,historical)):
                run('--precision','64','--encode',glob,effects=('pcmdsd','-p',loc,'dsd1024'),ok=False)
        run('--precision','64',effects=('pcmdsd','-p',historical,'dsd1024'),ok=False)
        run('--precision','64','--encode',historical,effects=('pcmdsd','-p',historical,'dsd1024'),ok=False)
        for flags in [('--encode','sdm1024'),('--encode','encode.sdm1024.v1.dsd1024'),('--encode','default'),('--encode','mastering'),('--multi-threaded',),('--auto-headroom',),('--dsd-clip','error'),('--buffer','1024'),('--buffer','32768')]:
            _,r,b=run('--precision','64',*flags);check(r);assert b==ref,flags
            assert all(row['headroom_applied_db']==0 for row in r['processing']['encoder'])
        _,r,b=run('--precision','64','--headroom','3');check(r);assert b!=ref
        assert all(abs(row['headroom_applied_db']-3)<1e-10 for row in r['processing']['encoder'])
        for flags in [('--encode','sdm1024'),('--precision','32','--encode','sdm1024'),('--precision','64','--encode','encode.mastering.v2.dsd1024'),('--precision','64','--encode','sdm1024-clipped-cubic')]:run(*flags,ok=False)
        # Owner 2026-12-24: binary64 DSD512 encoding runs; SDM-8 stays DSD1024-only.
        # The approved R15 DSD512 port (179ced1) made v3 the DSD512 default.
        _,r512,_=run('--precision','64',rate='dsd512')
        assert all(row['profile_id']=='encode.mastering.v3.dsd512' for row in r512['processing']['encoder']),r512
        run('--precision','64','--encode','sdm1024',rate='dsd256',ok=False)
        run('--precision','64',backend='invalid',ok=False)
        # Legacy routes must stay byte-identical to their pre-integration baseline.
        for precision in ((),('--precision','32')):
            _,r,b=run(*precision);assert all(row['profile_id']=='encode.mastering.v2.dsd1024' for row in r['processing']['encoder'])
            if a.baseline:
                _,_,old=run(*precision,exe=a.baseline.resolve());assert old==b
            # Historical exact mastering ID keeps its original policy label.
            plan=subprocess.run([str(sox),*precision,'--plan','--encode',historical,str(src),'-r','dsd1024',str(d/'plan.dsf')],capture_output=True,text=True,timeout=120)
            assert plan.returncode==0,plan.stderr
            j=json.loads(plan.stdout);assert j['policy']['encode']=='mastering' and j['encoder']['id']==historical,j
            for alias in ('default','mastering',historical):
                _,r,explicit=run(*precision,'--encode',alias,effects=('pcmdsd','-p',alias,'dsd1024'))
                assert explicit==b and all(row['profile_id']==historical for row in r['processing']['encoder'])
            for alias in aliases[2:]:
                run(*precision,effects=('pcmdsd','-p',alias,'dsd1024'),ok=False)
        # Real bit packing in both containers, verified by native repack to DSF.
        aligned=d/'aligned.wav';wav(aligned,2,44100,17)
        _,r,dsf=run('--precision','64',source=aligned);check(r,17408)
        _,r,dff=run('--precision','64',source=aligned,suffix='.dff');check(r,17408)
        native=d/'source.dff';native.write_bytes(dff)
        repacked=d/'repacked.dsf';q=subprocess.run([str(sox),str(native),str(repacked)],capture_output=True,text=True,timeout=60)
        assert q.returncode==0,q.stderr
        # Header and padding can differ on native repack; compare logical DSF data.
        def payload(b):
            assert b[:4]==b'DSD ' and b[28:32]==b'fmt ' and b[80:84]==b'data',b[:92]
            return b[92:92+int.from_bytes(b[84:92],'little')-12]
        assert payload(repacked.read_bytes())==payload(dsf)
        # Actual DSD64->DSD1024 binary64 transcode, plus AUTO replay.
        src64=d/'source64.dsf';q=subprocess.run([str(sox),'--precision','64',str(aligned),'-r','dsd64',str(src64)],capture_output=True,text=True,timeout=60)
        assert q.returncode==0,q.stderr
        _,r,b=run('--precision','64',source=src64);check(r,17408,route='native-binary64-transcode')
        _,r,other=run('--precision','64','--auto-headroom',source=src64);check(r,17408,route='native-binary64-transcode');assert b==other
        print('PASS single selector/default, strict precision, headroom, buffer parity, DSF/DFF, transcode, legacy route',hashlib.sha256(ref).hexdigest())

if __name__=='__main__':main()
