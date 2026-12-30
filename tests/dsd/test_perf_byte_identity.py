#!/usr/bin/env python3
"""No timing: compare every offered rate, precision, ISA and thread
configuration between two supplied binaries. Equal refusals are explicit
non-output rows, not byte-comparison passes."""
import argparse, concurrent.futures, hashlib, itertools, os, pathlib, subprocess, tempfile, wave, struct
from reference import fixtures
p=argparse.ArgumentParser()
p.add_argument('--parent',type=pathlib.Path,required=True)
p.add_argument('--candidate',type=pathlib.Path,required=True)
p.add_argument('--out',type=pathlib.Path,required=True)
p.add_argument('--jobs',type=int,default=6)
a=p.parse_args()
rates=(64,128,256,512,1024)
tiers=('auto','scalar','sse2','avx1','avx2','avx512')
threads=(1,2,16)
precisions=('auto','64')
with tempfile.TemporaryDirectory() as td:
    root=pathlib.Path(td); pcm=root/'source.wav'
    with wave.open(str(pcm),'wb') as w:
        w.setparams((2,4,88200,64,'NONE','not compressed'))
        w.writeframes(b''.join(struct.pack('<ii',i*1342177-42949664,42949664-i*1342177) for i in range(64)))
    for rate in rates:
        (root/f'{rate}.dsf').write_bytes(fixtures.make_dsf(fixtures.bits(65536,2),rate*44100))
    def run(case):
        family,rate,prec,tier,thread=case
        env={k:v for k,v in os.environ.items() if not k.startswith(('SOX_','LSX_','OMP_','GOMP_'))}
        env.update(OMP_NUM_THREADS=str(thread),OMP_DYNAMIC='FALSE',OMP_WAIT_POLICY='PASSIVE',
                   SOX_DSD_KERNEL_FIR=tier,SOX_DSD_KERNEL_SDM=tier,LC_ALL='C')
        with tempfile.TemporaryDirectory(dir=root) as tmp:
            d=pathlib.Path(tmp); out=d/('out.dsf' if family=='encode' else 'out.wav')
            args=['-R','-D','--dsd-layout-loss','warn','--precision',prec,'--multi-threaded']
            if family=='encode':args += [str(pcm),'-r','dsd'+str(rate),str(out)]
            else:args += ['--decode',family,str(root/f'{rate}.dsf'),'-r','88200','-b','32',str(out)]
            result=[]
            for exe in (a.parent,a.candidate):
                q=subprocess.run([str(exe.resolve()),*args],env=env,capture_output=True,timeout=240)
                result.append((q.returncode,hashlib.sha256(out.read_bytes()).hexdigest() if out.exists() else '-',
                               q.stderr.decode(errors='replace').strip().splitlines()[-1:] if q.returncode else []))
                out.unlink(missing_ok=True)
            status='PASS' if result[0]==result[1] and result[0][0]==0 else 'REFUSAL' if result[0]==result[1] and result[0][0]==2 else 'FAIL'
            return '\t'.join(map(str,(*case,status,result[0][0],result[1][0],result[0][1],result[1][1],str(result[0][2]),str(result[1][2]))))
    cases=itertools.product(('encode','mastering','wideband'),rates,precisions,tiers,threads)
    with concurrent.futures.ThreadPoolExecutor(max_workers=a.jobs) as pool,a.out.open('w') as f:
        f.write('family\trate\tprecision\ttier\tthreads\tstatus\tparent_rc\tcandidate_rc\tparent_sha256\tcandidate_sha256\tparent_error\tcandidate_error\n')
        for row in pool.map(run,cases): f.write(row+'\n');f.flush()
assert not any('\tFAIL\t' in line for line in a.out.read_text().splitlines())
