#!/usr/bin/env python3
"""DSD256 R5 route/selection, logical tail count, policy and refusal regression."""
import argparse, hashlib, json, os, pathlib, subprocess, tempfile, wave, struct, math

def main():
    ap=argparse.ArgumentParser();ap.add_argument('--sox',type=pathlib.Path,required=True);ap.add_argument('--unit',type=pathlib.Path,required=True);a=ap.parse_args()
    sox=a.sox.resolve();unit=a.unit.resolve();new='encode.mastering.v4.dsd256';old='encode.mastering.v1.dsd256'
    with tempfile.TemporaryDirectory(prefix='sdm256-') as tmp:
        d=pathlib.Path(tmp);src=d/'short.wav';dst=d/'out.dsf';rep=d/'report.json'
        with wave.open(str(src),'wb') as f:
            f.setnchannels(2);f.setsampwidth(2);f.setframerate(48000)
            f.writeframes(b''.join(struct.pack('<hh',int(10000*math.sin(i/7)),int(8000*math.sin(i/5))) for i in range(7)))
        def run(*args,backend='portable',ok=True,rate='dsd256'):
            dst.unlink(missing_ok=True);rep.unlink(missing_ok=True)
            p=subprocess.run([str(sox),*args,'--report',str(rep),str(src),'-r',rate,str(dst)],env={**os.environ,'SOX_DSD_SDM256_BACKEND':backend,'OMP_NUM_THREADS':'2'},capture_output=True,text=True,timeout=60)
            assert (p.returncode==0)==ok,(args,p.returncode,p.stderr)
            return p,json.loads(rep.read_text()) if rep.exists() else None
        for precision in [(),('--precision','64')]:
            hashes=[]
            for flags in [(),('--encode','default'),('--encode','mastering'),('--encode',new)]:
                p,r=run(*precision,*flags);assert r['status']=='complete' and int(r['output']['frames_written'])==1646,r
                assert all(x['profile_id']==new and x['qualified'] and x['sdm_kernel_actual']=='sdm256-r5-portable' and x['clip_ceiling_applied']==.5 and x['headroom_applied_db']==0 and x['sdm256_status']==0 for x in r['processing']['encoder']),r
                assert 'stability not yet retested' not in p.stderr
                hashes.append(hashlib.sha256(dst.read_bytes()).hexdigest())
            assert len(set(hashes))==1,hashes
            p,r=run(*precision,'--multi-threaded');assert hashlib.sha256(dst.read_bytes()).hexdigest()==hashes[0]
            p,r=run(*precision,'--auto-headroom','--dsd-clip','error');assert r['status']=='complete' and all(x['headroom_applied_db']==0 for x in r['processing']['encoder'])
            p,r=run(*precision,'--headroom','3');assert all(abs(x['headroom_applied_db']-3)<1e-10 for x in r['processing']['encoder'])
            # Portable is required on all hosts. An unavailable forced AVX2
            # must fail rather than silently fall back; on AVX2 it must match.
            env={**os.environ,'SOX_DSD_SDM256_BACKEND':'avx2'}
            capable=subprocess.run([str(unit),'--avx2-capable']).returncode
            assert capable in (0,77)
            q=subprocess.run([str(unit),'--self-test'],env=env,capture_output=True,text=True)
            if capable==0:
                assert q.returncode==0,(q.returncode,q.stderr)
                p,r=run(*precision,backend='avx2');assert hashlib.sha256(dst.read_bytes()).hexdigest()==hashes[0]
                assert all(x['sdm_kernel_actual']=='sdm256-r5-avx2' for x in r['processing']['encoder'])
            else:
                assert q.returncode==77,(q.returncode,q.stderr)
                p,r=run(*precision,backend='avx2',ok=False);assert not dst.exists()
                print('SKIP AVX2 parity: forced native tier failed; CLI refused too')
            p,r=run(*precision,backend='invalid',ok=False);assert not dst.exists()
        p,r=run('--encode',old);assert 'stability not yet retested' in p.stderr and all(x['profile_id']==old and x['clip_ceiling_applied']==.45 and abs(x['headroom_applied_db']+20*math.log10(.9))<1e-10 for x in r['processing']['encoder']),r
        p,r=run('--precision','64','--encode',old,ok=False);assert 'requires the R5 mastering profile' in p.stderr and not dst.exists()
        # Owner 2026-12-24: binary64 DSD512 encoding runs (CLANS-7 v2).
        for rate in ['dsd512']:
            p,r=run('--precision','64',rate=rate);assert r['status']=='complete' and dst.exists() and all(x['profile_id']=='encode.mastering.v2.dsd512' for x in r['processing']['encoder']),r
        p,r=run('--encode','sdm8',ok=False);assert not dst.exists()
        # Only the output-side binary64 encoder gate changes; an eligible
        # DSD64 decode can feed the new DSD256 encoder in the composed route.
        native=d/'source.dsf'
        p=subprocess.run([str(sox),'--precision','64',str(src),'-r','dsd64',str(native)],capture_output=True,text=True,timeout=60)
        assert p.returncode==0,p.stderr
        p=subprocess.run([str(sox),'--precision','64','--report',str(rep),str(native),'-r','dsd256',str(dst)],capture_output=True,text=True,timeout=60)
        assert p.returncode==0,p.stderr
        r=json.loads(rep.read_text());assert r['precision']['actual_route']=='native-binary64-transcode' and r['processing']['encoder'][0]['profile_id']==new,r
    print('PASS R5 CLI selection, both precisions, EOS, strict/auto/fixed headroom, backend, v1 replay and rate refusals')
if __name__=='__main__':main()
