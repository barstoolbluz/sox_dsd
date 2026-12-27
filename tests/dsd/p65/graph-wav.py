#!/usr/bin/env python3
"""Graph DSD input and ordinary uncompressed WAV writer on actual files."""
import os, pathlib, subprocess, sys, hashlib
binary, source, work=map(pathlib.Path,sys.argv[1:])
work.mkdir()
good=True
for mode in ('none','header','payload','pad'):
    for kind in ('new','symlink'):
        tag=f'{mode}-{kind}'
        path=work/(tag+'.wav')
        target=path if kind=='new' else work/(tag+'.target')
        if kind=='symlink':
            target.write_bytes(b'old output');path.symlink_to(target.name)
        args=[str(binary),'--precision','32','--single-threaded','-D','--combine','mix',str(source),str(source)]
        # Explicit graph decoder, mono, PCM8 and ONE sample to exercise odd pad.
        args+=['-c','1','-e','unsigned-integer','-b','8',str(path),'dsdpcm','96000','channels','1','trim','0','1s']
        r=subprocess.run(args,capture_output=True,env=dict(os.environ,P64_WAV_ERROR=mode,P63_MEM_KB='1048576'))
        ok=(r.returncode==0 and target.is_file()) if mode=='none' else (r.returncode==2 and not target.exists() and b'disk reservation' in r.stderr)
        if kind=='symlink':ok &= path.is_symlink()
        digest=hashlib.sha256(target.read_bytes()).hexdigest() if target.is_file() else '-'
        print(tag,r.returncode,digest,'PASS' if ok else 'FAIL',flush=True)
        if not ok:print(r.stderr.decode(errors='replace'),flush=True)
        good &= ok
sys.exit(not good)
