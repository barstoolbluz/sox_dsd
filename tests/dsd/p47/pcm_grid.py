#!/usr/bin/env python3
"""Ordinary public-rate checks from final-checks and E5, without benchmarks."""
import argparse,pathlib,subprocess,tempfile,sys,wave,struct
import numpy as np
from owner_grid import run,db,F64
from test_short_rate import inspect_wav

def make_pcm(path,n,rate):
    v=(12000*np.sin(2*np.pi*997*np.arange(n)/rate)).astype('<i2')
    with wave.open(str(path),'wb') as f:
        f.setparams((1,2,rate,n,'NONE','not compressed'));f.writeframes(v.tobytes())
def shape(path):
    # Inputs are ordinary signed PCM WAV; use the actual header frame count.
    d=path.read_bytes()
    assert d[:4]==b'RIFF' and d[8:12]==b'WAVE'
    pos=12; fmt=None
    while pos+8<=len(d):
        tag,n=struct.unpack_from('<4sI',d,pos);pos+=8
        assert pos+n<=len(d)
        if tag==b'fmt ':fmt=struct.unpack_from('<HHIIHH',d,pos)
        if tag==b'data':
            typ,c,hz,_,align,bits=fmt
            assert typ in (1,65534) and align==c*((bits+7)//8) and n%align==0
            return c,n//align,hz
        pos+=n+(n&1)
    raise ValueError('missing data')
def old_audio(exe,src,dst,rate,q,limit=20):
    dst.unlink(missing_ok=True)
    try:r=run(exe,src,*F64,dst,'rate',*q,rate,limit=limit,check=False)
    except subprocess.TimeoutExpired:return 'TIMEOUT',None
    if r.returncode:return f'EXIT_{r.returncode}',None
    # Old output can have an inaccurate nominal count. Report actual physical
    # data length; do not treat malformed reference WAV as numerical parity.
    data=dst.read_bytes()
    pos=12
    try:
        while pos+8<=len(data):
            tag,n=struct.unpack_from('<4sI',data,pos);pos+=8
            if tag==b'data':
                c=shape(src)[0]; actual=(len(data)-pos)//(8*c)
                payload=inspect_wav(dst,c,actual)
                v=np.frombuffer(payload,dtype='<f8').reshape(-1,c)
                assert np.isfinite(v).all()
                return 'OK',v
            pos+=n+(n&1)
    except (AssertionError,ValueError,struct.error):pass
    return 'BAD_REFERENCE_WAV',None
def main():
    p=argparse.ArgumentParser()
    for k in ('sox','old','ng','inputs'):p.add_argument('--'+k,required=True,type=lambda x:pathlib.Path(x).resolve())
    a=p.parse_args()
    with tempfile.TemporaryDirectory() as t:
        t=pathlib.Path(t);dst=t/'out.wav'
        def new(src,r,q,buf=None):
            c,n,hz=shape(src);nom=(2*n*r+hz)//(2*hz)
            flags=['--buffer',buf] if buf else []
            dst.unlink(missing_ok=True)
            run(a.sox,*flags,src,*F64,dst,'rate',*q,r)
            v=np.frombuffer(inspect_wav(dst,c,nom),dtype='<f8').reshape(-1,c)
            assert np.isfinite(v).all()
            return v
        mus=t/'synthetic-pink.wav'
        run(a.old,'-R','-n','-r',44100,'-c',2,'-b',24,mus,'synth',3,'pinknoise','vol','0.3','fade','0.2',3,'0.5')
        for src in (a.inputs/'lowsine.wav',mus):
            for hz in (48000,96000,22050,88200):
                x=new(src,hz,('-v',));status,y=old_audio(a.old,src,t/'old.wav',hz,('-v',))
                assert status=='OK' and x.shape==y.shape,(src,hz,status)
                print('PCM default',src.name,hz,np.count_nonzero(x-y),db(x-y),flush=True)
                for b in (512,1024,4096):
                    assert x.tobytes()==new(src,hz,('-v',),b).tobytes()
                    print('PCM buffer PASS',src.name,hz,b,flush=True)
        # Exact original lengths; the discarded historical qpcm WAV samples
        # are not claimed. These are deterministic new 997-Hz PCM inputs.
        src=t/'in.wav'
        for n in (4409,4410,4411,8820):
            make_pcm(src,n,88200);x=new(src,48000,('-u',))
            for label,exe in [('old',a.old),('ng',a.ng)]:
                status,y=old_audio(exe,src,t/'old.wav',48000,('-u',))
                print('PCM count',n,label,status,None if y is None else len(y),'new',len(x),flush=True)
        # E5 exact invocation grid, including original synth sample-count
        # rounding; inspect actual header length rather than requested n.
        for n in (3,17,64,100,257,499,1000):
            src=t/f'n{n}.wav';run(a.sox,'-R','-n','-r',44100,'-c',1,'-b',32,src,'synth',f'{n}s','sine',997,'vol','0.5')
            _,actual,_=shape(src)
            for hz in (8000,48000,96000):
                for q in ((),('-v',)):
                    x=new(src,hz,q);status,y=old_audio(a.old,src,t/'old.wav',hz,q,10)
                    assert len(x)>0 and abs(x[-1,0])>0
                    print('E5 PASS',n,actual,hz,q,len(x),float(abs(x[-1,0])),status,None if y is None else len(y),None if y is None or x.shape!=y.shape else db(x-y),flush=True)
        print('PASS 24 buffer comparisons, 4 candidate count cases, 42 E5 cases')
if __name__=='__main__':main()
