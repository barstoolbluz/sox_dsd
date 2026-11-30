#!/usr/bin/env python3
"""Native residual spectrum of the production SDM-12 adapter and v3 control.
Uses the supplied sin^20/long-double metrology, not an audio decoder.
All positive frequency bins through Nyquist are included exactly once."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tempfile


def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--r16-root',type=Path,required=True);ap.add_argument('--unit',type=Path,required=True);ap.add_argument('--out',type=Path,required=True)
    a=ap.parse_args();assert not sys.flags.optimize
    sys.path[:0]=[str(a.r16_root/'r16'),str(a.r16_root),str(a.r16_root/'reference')]
    import native as ref
    import metrology as m
    from compare import V3
    b=ref.b;np=b.np;C=b.C;assert np.__version__=='2.3.5'
    fs=b.FS;first=fs//4;n=fs+first
    bands=[(0,19),(20,19999),(20000,22050),(22051,23999),(24000,29999),(30000,39999),(40000,79999),(80000,159999),(160000,fs//2)]
    v3path=a.r16_root/'reference/v3/libv3.so';v3=C.CDLL(str(v3path));v3.dsd64_iq_init.argtypes=[C.POINTER(V3)];v3.dsd64_iq_process.argtypes=[C.POINTER(V3),b.P64,b.P8,C.c_size_t]
    fixtures=[('dc',0.,0),('tone',.5,1000),('tone',.5,10000),('tone',.5,21997)]
    data=dict(scope='native modulator input, exact admitted binary64, 0.25 s warmup then 1 s sin^20-tapered total residual, no decimation',rate=fs,controller=ref.CID[1],v3_sha256=b.fsha(v3path),unit_sha256=b.fsha(a.unit),rows=[])
    with tempfile.TemporaryDirectory() as tmp:
        inp,out,st=(Path(tmp)/f for f in ('input','bits','state'))
        for kind,peak,freq in fixtures:
            x=b.fixture(kind,peak,freq);xx=x[np.arange(n+63,dtype=np.int64)%fs];inp.write_bytes(xx.astype('<f8',copy=False).tobytes())
            subprocess.run([str(a.unit),str(inp),str(out),str(st),str(n),'1','0','0','101','1'],check=True,capture_output=True)
            y=np.frombuffer(out.read_bytes(),dtype=np.int8);assert len(y)==n
            z=np.empty(n,np.int8);v=V3();assert v3.dsd64_iq_init(C.byref(v))==0 and v3.dsd64_iq_process(C.byref(v),xx,z,n)==0
            row=dict(fixture=[kind,peak,freq],input_sha256=b.sha(xx.tobytes()),profiles={})
            for name,bits in [('sdm12',y),('v3',z)]:
                power=m.spectrum(bits[first:n].astype(np.longdouble)-xx[first:n].astype(np.longdouble))
                vals={f'{lo}-{hi}':m.db(np.sum(power[lo:hi+1],dtype=np.longdouble)) for lo,hi in bands}
                row['profiles'][name]=dict(bands_db_sacd=vals,packed_sha256=b.sha(np.packbits(bits>0,bitorder='big').tobytes()))
            data['rows'].append(row);a.out.write_text(json.dumps(data,indent=2)+'\n');print(kind,freq, row['profiles']['sdm12']['bands_db_sacd'],flush=True)
if __name__=='__main__':main()
