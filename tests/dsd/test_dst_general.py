#!/usr/bin/env python3
"""Independent native-byte DST acceptance and corruption tests."""
import argparse
import pathlib
import struct
import subprocess
import tempfile
from reference import verify

def native_bytes(path):
    b=path.read_bytes()
    if path.suffix=='.dff':
        c=next(x for x in verify.chunks(b,16,len(b)) if x['tag']=='DSD ')
        return b[c['payload_start']:c['payload_end']]
    _,_,_,_,ch,_,bps,frames,block,_=struct.unpack_from('<QIIIIIIQII',b,32)
    assert frames%8==0 and b[80:84]==b'data'
    out=bytearray(frames//8*ch)
    reverse=bytes(int(f'{x:08b}'[::-1],2) for x in range(256))
    for offset in range(0,frames//8,block):
        n=min(block,frames//8-offset)
        base=92+offset*ch
        for c in range(ch):
            data=b[base+c*block:base+c*block+n]
            out[offset*ch+c:(offset+n)*ch:ch]=data.translate(reverse) if bps==1 else data
    return bytes(out)

def main():
    ap=argparse.ArgumentParser()
    ap.add_argument('--sox',required=True,type=pathlib.Path)
    ap.add_argument('--owner-fixtures',required=True,type=pathlib.Path)
    a=ap.parse_args()
    failures=[]
    with tempfile.TemporaryDirectory() as td:
        td=pathlib.Path(td)
        def check(name,fn):
            try:fn();print('PASS',name,flush=True)
            except Exception as e:
                print('FAIL',name,repr(e),flush=True);failures.append(name)
        def convert(src,ext,expected=None):
            out=td/('out.'+ext);out.unlink(missing_ok=True)
            p=subprocess.run([str(a.sox.resolve()),'-D',str(src),str(out)],
               capture_output=True,text=True,timeout=180)
            if expected is None:
                assert p.returncode==2 and not out.exists(),(p.returncode,out.exists(),p.stderr[-600:])
            else:
                assert p.returncode==0 and out.exists(),(p.returncode,p.stderr[-600:])
                actual=native_bytes(out)
                assert actual==expected,(len(actual),len(expected),p.stderr[-600:])
        for ch in (2,6):
            src=a.owner_fixtures/f'coded-dsd64-{ch}ch.dst.dff'
            expected=(a.owner_fixtures/f'coded-dsd64-{ch}ch.expected.raw').read_bytes()
            for ext in ('dff','dsf'):
                check(f'coded-{ch}ch-{ext}',lambda:convert(src,ext,expected))
            b=src.read_bytes()
            top=verify.chunks(b,16,len(b)); dst=next(c for c in top if c['tag']=='DST ')
            frames=[c for c in verify.chunks(b,dst['payload_start'],dst['payload_end']) if c['tag']=='DSTF']
            crc=[c for c in verify.chunks(b,dst['payload_start'],dst['payload_end']) if c['tag']=='DSTC']
            # First and middle CRC-protected frame corruption; truncated physical stream.
            for k in (0,len(frames)//2):
                changed=bytearray(b); changed[frames[k]['payload_start']+frames[k]['payload_size']//2]^=1
                f=td/f'changed-{ch}-{k}.dff';f.write_bytes(changed)
                check(f'changed-{ch}-{k}',lambda:convert(f,'dsf'))
            f=td/f'crc-{ch}.dff';changed=bytearray(b);changed[crc[-1]['payload_start']+3]^=1;f.write_bytes(changed)
            check(f'crc-last-{ch}',lambda:convert(f,'dff'))
            f=td/f'truncated-{ch}.dff';f.write_bytes(b[:frames[-1]['payload_end']-7])
            check(f'truncated-{ch}',lambda:convert(f,'dsf'))
    return bool(failures)
if __name__=='__main__':raise SystemExit(main())
