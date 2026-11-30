#!/usr/bin/env python3
"""Replay a deterministic subset of the archived B600 receipts from zero.
Only the first two segments of each selected case are replayed. This is not
another full campaign and does not reinterpret the historical receipts."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tarfile
import tempfile
import time


def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--r16-root',type=Path,required=True);ap.add_argument('--unit',type=Path,required=True);ap.add_argument('--out',type=Path,required=True)
    a=ap.parse_args(); assert not sys.flags.optimize
    sys.path.insert(0,str(a.r16_root/'r16'));import native as ref
    b=ref.b; np=b.np; assert np.__version__=='2.3.5'
    # Preselect positive rail DC and 1 kHz full-scale tone for each bank.
    # Add the production bank's full-scale noise case as an adversarial test.
    archive=a.r16_root/'r3/input/soaks-r2.tar.zst'; records={}
    p=subprocess.Popen(['zstd','-dc',str(archive)],stdout=subprocess.PIPE)
    with tarfile.open(fileobj=p.stdout,mode='r|') as tar:
        for m in tar:
            if m.isfile() and m.name.endswith(('/spec.json','/00000000.receipt.json','/00000001.receipt.json')):
                path=Path(m.name);records.setdefault(path.parent.name,{})[path.name]=json.load(tar.extractfile(m))
    assert p.wait()==0
    results=[]; selected=[]
    for key,row in sorted(records.items()):
        sp=row['spec.json']; cid=sp['candidate']; kind=sp['kind'];freq=sp['freq']
        if cid not in ref.CID or float.fromhex(sp['peak'])!=.5:continue
        if not (kind=='dc' or (kind=='tone' and freq==1000) or (kind=='noise' and cid==ref.CID[1])):continue
        selected.append((key,row))
    assert len(selected)==5,len(selected)
    with tempfile.TemporaryDirectory() as tmp:
        inp,out,state=(Path(tmp)/v for v in ('input','output','state'))
        for key,row in selected:
            sp=row['spec.json'];cid=sp['candidate'];x=b.fixture(sp['kind'],float.fromhex(sp['peak']),sp['freq']);assert b.sha(b.canon(sp))==key
            actual_fixture=b.sha(x.astype('<f8',copy=False).tobytes());assert actual_fixture==sp['fixture_sha256'],(key,actual_fixture,sp['fixture_sha256'])
            r0=row['00000000.receipt.json'];r1=row['00000001.receipt.json'];assert r0['digest']==b.sha(b.canon(r0['record'])) and r1['digest']==b.sha(b.canon(r1['record']))
            assert r0['record']['previous']==key and r1['record']['previous']==r0['digest'] and r1['record']['before']==r0['record']['after']
            n=2*b.FS;inp.write_bytes(np.concatenate((x,x,x[:63])).astype('<f8',copy=False).tobytes())
            t=time.monotonic();v=subprocess.run([str(a.unit),str(inp),str(out),str(state),str(n),str(ref.CID.index(cid)),'3','0','101','1'],check=True,capture_output=True,text=True)
            y=np.frombuffer(out.read_bytes(),dtype=np.int8);assert len(y)==n
            packed=[b.sha(np.packbits(y[i*b.FS:(i+1)*b.FS]>0,bitorder='big').tobytes()) for i in (0,1)]
            assert packed==[r0['record']['packed_sha256'],r1['record']['packed_sha256']],(key,'bits')
            after=b.snap(b.State.from_buffer_copy(state.read_bytes()));assert after==r1['record']['after'],(key,'state')
            results.append(dict(case=key,controller=cid,fixture=sp['kind'],freq=sp['freq'],input_sha256=actual_fixture,reference_digests=[r0['digest'],r1['digest']],packed_sha256=packed,final_state_sha256=b.sha(b.canon(after)),backend_and_workers=v.stdout.strip(),wall_seconds=time.monotonic()-t))
            a.out.write_text(json.dumps(results,indent=2)+'\n');print(key[:12],cid[:12],sp['kind'],sp['freq'],'PASS',flush=True)
    print('PASS: 5 cases, 10 consecutive one-second segments; packed bits for each and final states')
if __name__=='__main__':main()
