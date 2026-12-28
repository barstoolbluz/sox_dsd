#!/usr/bin/env python3
"""OI-W2-02: exact admitted PCM on the supplied T2 short transcode.

Use separately built R15 and candidate executables with the P73 test-only
native capture patches applied. Never change the expected reference digest
or use a synthetic fixture. The captured streams are temporary.
"""
import argparse
import hashlib
import os
from pathlib import Path
import re
import subprocess
import tempfile

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--reference', type=Path, required=True)
    p.add_argument('--candidate', type=Path, required=True)
    p.add_argument('--fixture', type=Path, required=True)
    args=p.parse_args()
    assert hashlib.sha256(args.fixture.read_bytes()).hexdigest() == (
        '4cfa08a5f5f281522ea0d145dc5305dfbf0e039c8905062dbaea12424d83435d')
    # FINAL_EDGE short direct decode extent 43 at 88200 Hz.
    # Source SRC 1945/4, interpolation SRC 2009/4 then 273/8.
    # Whole-stage supports carried to 11289600 Hz; prefilter 117 at 352800.
    bound=43*128+1945*32+2009*8+273+117*32
    assert bound==87833
    failures=[]
    with tempfile.TemporaryDirectory(prefix='p73-interior-') as tmp:
        root=Path(tmp)
        for prec in ([], ['--precision','64']):
            for exe, name in ((args.reference,'reference'),(args.candidate,'candidate')):
                prefix=root/name
                out=root/'result.dsf'
                out.unlink(missing_ok=True)
                env={k:v for k,v in os.environ.items() if not re.match(
                    r'^(SOX_|LSX_|OMP_|GLIBC_TUNABLES$)', k)}
                env.update(P73_NATIVE_CAPTURE=str(prefix), LC_ALL='C',
                    OMP_NUM_THREADS='1', OMP_WAIT_POLICY='PASSIVE', OMP_DYNAMIC='FALSE',
                    GLIBC_TUNABLES='glibc.cpu.hwcaps=-AVX2,-FMA')
                r=subprocess.run([str(exe.resolve()),'-V4',*prec,str(args.fixture.resolve()),
                    '-r','dsd256',str(out)],env=env,capture_output=True,check=True)
                assert b'P73-CAPTURE profile=encode.mastering.v4.dsd256' in r.stderr
            for ch in (0,1):
                with (root/f'reference.{ch}').open('rb') as a, (root/f'candidate.{ch}').open('rb') as b:
                    n=a.seek(0,2)//8
                    assert n==b.seek(0,2)//8==1128960
                    a.seek(bound*8); b.seek(bound*8)
                    remaining=n-2*bound; index=bound; count=0; first=None
                    while remaining:
                        take=min(remaining,65536)
                        x=memoryview(a.read(take*8)).cast('Q')
                        y=memoryview(b.read(take*8)).cast('Q')
                        assert len(x)==len(y)==take
                        for i,(s,t) in enumerate(zip(x,y)):
                            if s!=t:
                                count+=1
                                if first is None:first=index+i
                        remaining-=take;index+=take
                    print(f'{prec or "default"} channel {ch}: interior={count}, first={first}')
                    if count:failures.append((prec,ch,count,first))
                for name in ('reference','candidate'):(root/f'{name}.{ch}').unlink()
    assert not failures, failures

if __name__=='__main__': main()
