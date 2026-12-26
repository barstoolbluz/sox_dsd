#!/usr/bin/env python3
"""Native-only ordinary owner edge grids. No elapsed-time collection.

The missing historical harness.py and span-final.py are not reconstructed
as exact source: independently specified comparisons use the retained
owner fixture bytes and documented statistics.
"""
import argparse
import hashlib
import math
import pathlib
import re
import subprocess
import sys
import tempfile
import wave
import numpy as np
sys.path.insert(0,str(pathlib.Path(__file__).resolve().parents[1]))
from test_edge_extended import read_bits, write_dsf, write_dff
from test_owner_edge import raw64
from test_short_rate import inspect_wav

ROUTES=(('legacy',False),('mastering',True),('wideband',True))
ALL=ROUTES+(('mastering',False),('wideband',False))
F64=('-t','wav','-e','floating-point','-b','64')
RATES=(2822400,5644800,11289600,22579200,45158400)
def db(x):
    x=np.asarray(x)
    assert np.isfinite(x).all()
    p=float(np.max(np.abs(x),initial=0))
    return 20*math.log10(p) if p else -math.inf

def windows(x,ms=48):
    assert x.ndim==2 and x.shape[1]==2 and len(x)>=5*ms
    w=np.max(np.abs(x[:len(x)//ms*ms].reshape(-1,ms,2)),axis=1)
    assert np.isfinite(w).all()
    return w[0],np.median(w[2:-2],axis=0),np.max(w[2:-2],axis=0),w[-1]

def span(x,y,sr):
    assert x.shape==y.shape and np.isfinite(x).all() and np.isfinite(y).all()
    d=x-y; n=len(d)
    nz=np.flatnonzero(np.any(d!=0,axis=1)); h=nz[nz<n//2]; t=nz[nz>=n//2]
    return ((h[-1]+1)*1000/sr if len(h) else 0,
            (n-t[0])*1000/sr if len(t) else 0,
            *[db(d[k*sr//1000:n-k*sr//1000]) for k in (2,5,10,40)])

def offsets(nbytes,hz,n=64):
    # Distinct, uniformly spaced midstream 0.25-second cuts with exact
    # 48-kHz phase alignment; original random offsets are unavailable.
    align=hz//4800; length=(hz//32//align)*align
    lo=(hz//64+align-1)//align
    hi=(nbytes-length-hz//64)//align
    assert hi-lo>=n-1
    o=[(lo+i*(hi-lo)//(n-1))*align for i in range(n)]
    assert len(set(o))==n and o[-1]+length<=nbytes
    return o,length

def digest(p):return hashlib.sha256(p.read_bytes()).hexdigest()

def run(exe,*args,limit=900,check=True):
    return subprocess.run([str(exe),*map(str,args)],capture_output=True,timeout=limit,check=check)

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for k in ('sox','old','ng','inputs','fixtures','output'):
        p.add_argument('--'+k,required=True,type=lambda x:pathlib.Path(x).resolve())
    a=p.parse_args();a.output.mkdir()
    with tempfile.TemporaryDirectory(dir=a.output) as t:
        t=pathlib.Path(t); wav=t/'out.wav'; dsf=t/'cut.dsf'; dff=t/'cut.dff'
        def dec(exe,src,route,frames=None):
            wav.unlink(missing_ok=True)
            path,prec=route
            if exe==a.old and path!='legacy' and ('256' in src.name or '11289600' in src.name or '22579200' in src.name or '45158400' in src.name):
                prec=False
            x=np.array(raw64(str(exe),src,wav,path,prec)).reshape(-1,2)
            assert np.isfinite(x).all()
            if frames is not None: assert len(x)==frames,(src,route,len(x),frames)
            return x
        def cut(hz,ch,dst=dsf):
            write_dsf(dst,hz,ch);return dst
        def note(*args):print(*args,flush=True)
        def hash_fixture(src):note('fixture',src.name,digest(src))
        # Final-checks repro, span and per-channel floor. Same retained input
        # bytes, not the omitted historic WAV references.
        for rate,hz in zip((64,128,256),RATES):
            src=a.inputs/f'M-sil-dsd{rate}.dsf';ch=read_bits(src,hz);hash_fixture(src)
            refs=dec(a.ng,src,ROUTES[0],48000)
            note('floor',rate,'ng',*[tuple(db([v]) for v in w) for w in windows(refs)])
            for r in ROUTES:
                x=dec(a.old,src,r,48000);y=dec(a.sox,src,r,48000)
                other=dec(a.sox,a.inputs/f'M-sil-dsd{rate}.dff',r,48000)
                assert y.tobytes()==other.tobytes(),(rate,r,'DSF/DFF')
                note('span',rate,r,*span(x,y,48000))
                for label,z in [('old',x),('new',y)]:
                    note('floor',rate,r,label,*[tuple(db([v]) for v in w) for w in windows(z)])
            # 64 distinct cuts at each of 3 rates, 7 comparator/route cells.
            # Original criterion: each candidate median and worst below ng.
            o,n=offsets(len(ch[0]),hz); rows={}
            for label,exe,r in [('ng',a.ng,ROUTES[0])]+[(label,exe,r) for label,exe in [('old',a.old),('new',a.sox)] for r in ROUTES]:
                peaks=[]
                for idx,off in enumerate(o):
                    src=cut(hz,tuple(c[off:off+n] for c in ch),t/f'cut-{rate}.dsf')
                    y=dec(exe,src,r,n*8*48000//hz)
                    v=(db(y[:48]),db(y[-48:]));peaks.append(v)
                    note('cut',rate,label,r[0],idx,off,n,*v)
                z=np.array(peaks); summary=tuple(v for j in (0,1) for v in (float(np.median(z[:,j])),float(np.max(z[:,j]))))
                # Median of dB values follows printed historical convention.
                rows[label,r[0]]=summary;note('cut-summary',rate,label,r[0],*summary)
            for r in ROUTES:
                assert all(x<=y for x,y in zip(rows['new',r[0]],rows['ng','legacy'])),(rate,r,rows)
        for name in ('idle-4b.dsf','idle-69.dsf'):
            src=a.inputs/name;hash_fixture(src)
            for r in ALL:
                x=dec(a.old,src,r,48000);y=dec(a.sox,src,r,48000)
                if not r[1]:assert x.tobytes()==y.tobytes(),(name,r)
                note('idle-span',name,r,*span(x,y,48000))
        # V5 exact lengths, candidate nominal counts. Baseline old hangs
        # or nonnominal counts already recorded, not repeated here.
        hz=RATES[0];ch=read_bits(a.inputs/'M-sil-dsd64.dsf',hz)
        for n in (1,8,9,100,101,1000,4410,17640,17641,40000):
            cut(hz,tuple(c[:n] for c in ch));frames=(2*n*8*48000+hz)//(2*hz)
            for r in ROUTES:dec(a.sox,dsf,r,frames);note('V5 PASS',n,r,frames)
        # V6 reproduced offsets, retained M-sil rather than omitted M-sil2.
        def stereo(name,left,right,routes):
            assert len(left)==len(right)
            for r in routes:
                x=dec(a.sox,cut(hz,(left,right)),r)
                y=dec(a.sox,cut(hz,(left,left)),r,len(x))
                z=dec(a.sox,cut(hz,(right,right)),r,len(x))
                assert x[:,0].tobytes()==y[:,0].tobytes() and x[:,1].tobytes()==z[:,1].tobytes(),(name,r)
                note(name,'PASS',r,len(x))
        stereo('V6',ch[0][100000:200000],ch[0][250000:350000],ROUTES)
        # V7 fade exactly as described, deterministic synthetic generation.
        fade=t/'fade.wav';f=t/'fade.dsf'
        run(a.old,'-R','-n','-r',44100,'-c',2,'-b',24,fade,'synth','1.5','sine',997,'vol','0.1','fade',0,'1.5','0.5','pad',0,'0.25')
        run(a.old,fade,'-r',hz,f);hash_fixture(f)
        for r in ROUTES:
            x=dec(a.old,f,r,84000);y=dec(a.sox,f,r,84000);d=x-y
            note('V7',r,*span(x,y,48000),db(d[48:48000]),db(d[9600:-9600]),db(y[:48]),db(y[-48:]))
            e=(0,1,2,5,10,40,200)
            note('fade-bands',r,*[db(d[i*48:j*48]) for i,j in zip(e,e[1:])],*[db(d[len(d)-j*48:len(d)-i*48]) for i,j in zip(e,e[1:])])
        # V8 same old-encoded quarter-second silence, old/default and new/64.
        sw=t/'sil25.wav';run(a.old,'-R','-n','-r',44100,'-c',2,'-b',24,sw,'trim',0,'0.25')
        for rate in RATES[3:]:
            src=t/f'sil-{rate}.dsf';run(a.old,sw,'-r',rate,src);hash_fixture(src)
            for r in ROUTES:
                for label,exe in [('old',a.old),('new',a.sox)]:
                    if r[0]=='legacy':
                        # Original V8 requests output rate without an explicit rate effect.
                        wav.unlink(missing_ok=True)
                        run(exe,'-D',src,'-r',48000,*F64,wav)
                        x=np.frombuffer(inspect_wav(wav,2,12000),dtype='<f8').reshape(-1,2)
                    else:
                        x=dec(exe,src,r,12000)
                    note('V8',label,rate,r,db(x[:48]),db(x[-48:]))
        # V10 exact idle prefix length and low-sine encode as documented.
        src=t/'lowsine64.dsf';run(a.old,a.inputs/'lowsine.wav','-r',hz,src)
        lo=read_bits(src,hz);left=bytes([0x69])*(hz//80)+lo[0][:hz//16]
        stereo('V10',left,ch[0][:len(left)],ALL)
        for r in ALL:
            cut(hz,(left,left));x=dec(a.old,dsf,r);y=dec(a.sox,dsf,r,len(x))
            note('V10 old-new first 50ms',r,db((x-y)[:2400]))
        # E1–E4 exact route, cut, transcode and encode grids.
        cuts={}
        for rate in RATES[2:]:
            for name in ('sil','sig'):
                src=a.fixtures/f'{name}-{rate}.dsf';bits=read_bits(src,rate)
                off=rate//16;n=rate//16
                dst=t/f'{name}{rate}.dsf';cut(rate,tuple(c[off:off+n] for c in bits),dst);cuts[name,rate]=dst;hash_fixture(dst)
        sine=t/'sine.wav';sil=t/'sil.wav'
        run(a.sox,'-R','-n','-r',88200,'-c',2,'-b',24,sine,'synth','0.5','sine',997,'vol','0.25')
        run(a.sox,'-R','-n','-r',88200,'-c',2,'-b',24,sil,'trim',0,'0.5')
        specs=[('native-binary64-encode',[sine,'-r',RATES[3],t/'plan.dsf'])]
        for prof,rate,out in [('mastering',RATES[2],48000),('wideband',RATES[4],48000),('mastering',RATES[2],RATES[0]),('wideband',RATES[3],RATES[4]),('mastering',RATES[4],RATES[3])]:
            pcm=out==48000
            specs.append(('native-binary64-pcm' if pcm else 'native-binary64-transcode',['--decode',prof,cuts['sig',rate],'-r',out,*((*F64,t/'plan.wav') if pcm else (t/'plan.dsf',))]))
        for expect,args in specs:
            for label,exe,want in [('old',a.old,'refused-before-output'),('new',a.sox,expect)]:
                result=run(exe,'--plan','--precision',64,*args,check=False)
                m=re.findall(rb'"actual_route"\s*:\s*"([^"]+)"',result.stdout+result.stderr)
                assert m==[want.encode()],(label,want,m)
                assert label=='old' or result.returncode==0
                note('E1',label,want)
        for name,rate,out in [('sig',RATES[2],RATES[0]),('sig',RATES[3],RATES[2]),('sig',RATES[4],RATES[3]),('sig',RATES[3],RATES[4]),('sil',RATES[3],RATES[2])]:
            dst=t/f'trans-{out}.dsf';dst.unlink(missing_ok=True)
            run(a.sox,'--precision',64,'--decode','mastering',cuts[name,rate],'-r',out,dst)
            assert len(read_bits(dst,out)[0])*8==out//2
            y=dec(a.sox,dst,ROUTES[1],24000);note('E2',name,rate,out,db(y[:48]),db(y[-48:]))
        for src in (sil,sine):
            files=[]
            for label,flags in [('p64',['--precision','64']),('default',[])]:
                dst=t/f'{src.stem}-{label}.dsf';run(a.sox,*flags,src,'-r',RATES[3],dst)
                y=dec(a.sox,dst,ROUTES[1],24000);note('E3',src.stem,label,digest(dst),db(y[:48]),db(y[-48:]));files.append(dst)
            note('E3 bitstream identity',src.stem,files[0].read_bytes()==files[1].read_bytes())
        for rate in RATES[2:]:
            for prof in ('mastering','wideband'):
                x=dec(a.sox,cuts['sig',rate],(prof,True),24000);y=dec(a.sox,cuts['sig',rate],(prof,False),24000)
                note('E4',rate,prof,float(np.max(np.abs(x-y)))*2**31)
        note('PASS ordinary DSD grid; review descriptive floor/span and E3/E4 measurements')
if __name__=='__main__':main()
