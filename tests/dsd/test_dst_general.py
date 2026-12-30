#!/usr/bin/env python3
"""Independent native-byte DST acceptance and corruption tests."""
import argparse
import pathlib
import struct
import subprocess
import tempfile
from reference import verify, fixtures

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

def make_frame(ch,rate,shared_seg,shared_map,shared_p,method):
    """Hand-built all-zero arithmetic stream. For zero filter, residual one
    produces one at every bit. The second mapping selects a -1 tap, which
    alternates on the immediately previous bit. No decoder is used as oracle."""
    n=rate//75//8
    bits=[]
    def put(v,w):bits.extend((v>>i)&1 for i in range(w-1,-1,-1))
    def segmentation(shared,minimum):
        put(shared,1)
        for c in range(1 if shared else ch):
            put(0,1);put(1,(n-minimum).bit_length())
            put(128+c,(n-minimum).bit_length());put(1,1)
    put(1,1);put(shared_p,1)
    segmentation(shared_seg,128)
    if not shared_p:segmentation(shared_seg,4)
    put(shared_p,1)
    def mapping(shared):
        put(shared,1);count=1
        for c in range(1 if shared else ch):
            for j in range(1 if c==0 else 0,2):
                v=j
                put(v,count.bit_length())
                if v==count:count+=1
    mapping(shared_map)
    if not shared_p:mapping(shared_map)
    for c in range(ch):put(c&1,1)
    # Table 0: coded zero taps, each Rice residual zero.
    put(4,7);put(1,1);put(method,2)
    for _ in range(method+1):put(0,9)
    put(0,3)
    for _ in range(5-method-1):put(1,1)
    # Table 1: uncoded one negative tap.
    put(0,7);put(0,1);put(511,9)
    # Ptable 0: coded constant 1; prediction yields the same coefficient.
    put(4,6);put(1,1);put(method,2)
    for _ in range(method+1):put(0,7)
    put(0,3)
    for _ in range(5-method-1):put(1,1)
    put(0,6);put(0,1);put(127,7)
    put(0,1) # arithmetic marker; zero extension is legal
    while len(bits)%8:put(0,1)
    packet=bytes(sum(bits[i+j]<<(7-j) for j in range(8)) for i in range(0,len(bits),8))
    # Whole first segment is one, then 0x55 from a negative one-tap predictor.
    raw=bytes(255 if i<128+(0 if shared_seg else c) else 0x55
              for i in range(n) for c in range(ch))
    return packet,raw

def crc32_dst(raw):
    c=0
    for v in raw:
        c^=v<<24
        for _ in range(8):c=((c<<1)&0xffffffff)^(0x80000011 if c&0x80000000 else 0)
    return c

def container(ch,rate,packet,raw):
    ids=[b'MLFT',b'MRGT',b'C   ',b'LFE ',b'LS  ',b'RS  '][:ch]
    if ch==1:ids=[b'C   ']
    prop=fixtures.chunk(b'FS  ',struct.pack('>I',rate))
    prop+=fixtures.chunk(b'CHNL',struct.pack('>H',ch)+b''.join(ids))
    prop+=fixtures.chunk(b'CMPR',b'DST '+bytes([3])+b'DST')
    payload=fixtures.chunk(b'FRTE',struct.pack('>IH',1,75))
    payload+=fixtures.chunk(b'DSTF',packet)
    payload+=fixtures.chunk(b'DSTC',struct.pack('>I',crc32_dst(raw)))
    return fixtures.chunk(b'FRM8',b'DSD '+fixtures.chunk(b'FVER',bytes.fromhex('01050000'))+
        fixtures.chunk(b'PROP',b'SND '+prop)+fixtures.chunk(b'DST ',payload))

def main():
    ap=argparse.ArgumentParser()
    ap.add_argument('--sox',required=True,type=pathlib.Path)
    ap.add_argument('--owner-fixtures',type=pathlib.Path)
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
        for rate in (2822400,5644800,11289600):
            for ch in range(1,7):
                for shared in (0,1):
                    packet,raw=make_frame(ch,rate,shared,shared,shared,(ch+shared)%3)
                    f=td/'segments.dff';f.write_bytes(container(ch,rate,packet,raw))
                    check(f'segments-{rate}-{ch}-{shared}',lambda:convert(f,'dff',raw))
                # Verbatim frame at each channel/rate.
                raw=bytes((i*17+3)&255 for i in range(rate//75//8*ch))
                f=td/'verbatim.dff';f.write_bytes(container(ch,rate,b'\0'+raw,raw))
                check(f'raw-{rate}-{ch}',lambda:convert(f,'dff',raw))
        for ch in ((2,6) if a.owner_fixtures else ()):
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
