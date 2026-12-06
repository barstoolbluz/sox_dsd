#!/usr/bin/env python3
"""Selection, gain, length and worker dispatch through the actual CLI."""
import argparse, json, math, os, struct, subprocess, tempfile, wave
from pathlib import Path
from test_cli_usability import payload_dsf

def main():
    p=argparse.ArgumentParser();p.add_argument('--sox',type=Path,required=True);p.add_argument('--unit',type=Path,required=True);a=p.parse_args()
    sox=a.sox.resolve();unit=a.unit.resolve();profile='encode.sdm7.v1.dsd64'
    with tempfile.TemporaryDirectory(prefix='sox-sdm7-') as tmp:
        d=Path(tmp);n=1027;wav=d/'input.wav';dst=d/'output.dsf';report=d/'report.json'
        with wave.open(str(wav),'wb') as f:
            f.setparams((2,2,44100,n,'NONE','not compressed'))
            f.writeframes(b''.join(struct.pack('<h',round(12000*math.sin(i*2*math.pi*k/44100))) for i in range(n) for k in (997,1531)))
        def run(*args,ok=True,env=None):
            r=subprocess.run([str(sox),*map(str,args)],capture_output=True,text=True,env=env,timeout=120)
            assert (r.returncode==0)==ok,(args,r.returncode,r.stderr);return r
        for prec in ((),('--precision','64')):
            flags=(*prec,'--encode','sdm7')
            enc=json.loads(run(*flags,'--plan',wav,'-r','dsd64',dst).stdout)['encoder']
            assert enc['id']==profile and enc['qualified'] is False and enc['sdm7_release_qualification'],enc
            assert enc['warning_clip_ceiling']==.5 and enc['planned_linear_gain']==1 and enc['modulator_input_scale']==.5,enc
            for rate in ('dsd128','dsd256','dsd512','dsd1024'):
                for sel in ('sdm7',profile):run(*prec,'--encode',sel,wav,'-r',rate,d/'bad.dsf',ok=False)
            for invalid in ('-1','4','x','03'):run(*flags,'--sdm7-workers',invalid,wav,'-r','dsd64',d/'bad.dsf',ok=False)
            run(*prec,'--sdm7-workers','0',wav,'-r','dsd64',d/'bad.dsf',ok=False)
            run(*flags,'--sdm12-workers','0',wav,'-r','dsd64',d/'bad.dsf',ok=False)
            reference=None
            for backend in ('portable','avx','avx2','avx512'):
                env={**os.environ,'SOX_DSD_SDM7_BACKEND':backend,'OMP_NUM_THREADS':'2','OMP_DYNAMIC':'FALSE','OMP_PROC_BIND':'false'}
                # Unsupported forced backends fail rather than execute unsafe instructions.
                probe=subprocess.run([str(sox),*flags,'--sdm7-workers','0',wav,'-r','dsd64',dst],capture_output=True,env=env,timeout=120)
                if probe.returncode:
                    # Only skip when the host lacks the relevant ISA flags.
                    cpu=Path('/proc/cpuinfo');features=set(cpu.read_text().split()) if cpu.exists() else set()
                    required={'avx','pni','ssse3','sse4_1','sse4_2','popcnt'}
                    if backend in ('avx2','avx512'):required|={'avx2','fma','bmi2'}
                    if backend=='avx512':required|={'avx512f','avx512dq','avx512vl','avx512_vpopcntdq'}
                    assert backend!='portable' and not required<=features,(backend,probe.stderr)
                    print('SKIP unavailable ISA',backend,flush=True);continue
                if not prec:subprocess.run([str(unit),'--self-test'],env=env,check=True,timeout=120)
                for workers in range(4):
                    dst.unlink(missing_ok=True)
                    run(*prec,'--encode',profile,'--sdm7-workers',workers,'--report',report,wav,'-r','dsd64',dst,env=env)
                    j=json.loads(report.read_text());assert j['status']=='complete' and int(j['output']['native_completed_frames'])==n*64,j
                    for row in j['processing']['encoder']:
                        assert row['profile_id']==profile and row['qualified'] is False and row['sdm7_status']==0,row
                        assert row['sdm7_workers_requested']==workers and row['sdm_kernel_actual']=='sdm7-'+backend,row
                        assert row['clip_ceiling_applied']==.5 and row['headroom_applied_db']==0,row
                    bits=payload_dsf(dst,2,n*64)
                    if reference is None:reference=bits
                    assert bits==reference,(prec,backend,workers)
                    print('PASS',prec or 'legacy',backend,workers,flush=True)
            assert reference is not None
            dst.unlink(missing_ok=True)
            run(*prec,wav,'-r','dsd64',dst,'pcmdsd','-p','sdm7','dsd64')
            assert payload_dsf(dst,2,n*64)==reference
if __name__=='__main__':main()
