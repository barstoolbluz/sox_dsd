#!/usr/bin/env python3
"""Short untimed AM3 donor comparisons using new exact dyadic fixtures."""
import hashlib, os, pathlib, subprocess, sys, tempfile
import numpy as np
P=pathlib.Path
r7,r12,units=map(lambda x:P(x).resolve(),sys.argv[1:])
def sha(x): return hashlib.sha256(x).hexdigest()
def check(x,msg):
    if not x: raise RuntimeError(msg)
check(np.__version__=="2.3.5" and sys.byteorder=="little","fixture environment")
r13=r7/"build/libsdm7-r6-portable.so"
r16=r12/"r16/bin/full.so"
for p,h in ((r13,"30a1a43c25648b9944aa652ec017d552b126e0a81c770b6896cc7e52119e5997"),
            (r16,"e33660958d4bce623642cbca5c6250265f77aac56606683cfdb00b0a86b8b287")):
    check(sha(p.read_bytes())==h,"donor identity "+str(p))
    print(p.name,h,flush=True)
sys.path.insert(0,str(r7/"tools"))
os.chdir(r7)
from qualify_r4 import State,Stats,backend,call,coeff,controller,load_candidate,CID
lib,fn=backend(r13)
row=load_candidate(CID);c,v=coeff(row),controller(row)
os.environ.pop("SOX_DSD_SDM7_BACKEND",None)
with tempfile.TemporaryDirectory() as d:
    inp,out,st=(P(d)/n for n in ("input","output","state"))
    for n in (1024,2112,4160):
        x=np.array([(((i*17+i//13)%127)-63)/128 for i in range(n)],dtype="<f8")
        s,r=State(),Stats();rc,y=call(fn,c,v,s,r,n,x,0.,True)
        check(rc==0 and r.samples==n,"R13 oracle")
        expect=y.tobytes()+bytes(s)+bytes(r);inp.write_bytes(x.tobytes())
        for irregular in (0,1):
            p=subprocess.run([str(units/"unit7"),str(inp),str(out),"0",str(irregular)],check=True,capture_output=True,text=True)
            check(out.read_bytes()==expect,"R13 parity")
            print("R13",n,irregular,sha(expect),p.stderr.strip(),"PASS",flush=True)
    sys.path.insert(0,str(r12/"r16"))
    os.chdir(r12)
    import native as ref
    b=ref.b;lib=b.library(r16)
    lib.beam12_speculative_backend.restype=b.C.c_char_p
    check(b"avx512" in lib.beam12_speculative_backend(),"R16 reference backend")
    oracle=ref.wrapper(lib,0)
    for ci,cid in enumerate(ref.CID):
        p,_=ref.frozen(b.BYID[cid],**ref.OPTS)
        for n in (257,1057):
            for continuation in (0,1):
                x=np.array([(((i*29+i//7)%97)-48)/128 for i in range(n+63*continuation)],dtype="<f8")
                xx=x if continuation else np.concatenate((x,np.zeros(63)))
                s=b.init(lib);y,status=b.process(oracle,p,s,xx,n)
                check(status==0 and len(y)==n,"R16 oracle")
                inp.write_bytes(x.tobytes())
                q=subprocess.run([str(units/"unit12"),str(inp),str(out),str(st),str(n),str(ci),"0","0","61",str(continuation)],check=True,capture_output=True,text=True)
                check(out.read_bytes()==y.tobytes(),"R16 bits")
                check(b.snap(b.State.from_buffer_copy(st.read_bytes()))==b.snap(s),"R16 full state")
                print("R16",ci,n,continuation,sha(y.tobytes()),sha(b.canon(b.snap(s))),q.stdout.strip(),"PASS",flush=True)
