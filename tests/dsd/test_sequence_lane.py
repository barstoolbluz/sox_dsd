#!/usr/bin/env python3
"""OI-W2-05: each sequence segment gets its own reference graph; the
writer is continuous. Compare against independently reconstructed segments."""
import argparse, math, os, pathlib, re, subprocess, tempfile
from test_layout import dff
from reference import fixtures

p=argparse.ArgumentParser()
p.add_argument('--sox',type=pathlib.Path,required=True)
p.add_argument('--r15c',type=pathlib.Path)
a=p.parse_args()
sox=str(a.sox.resolve())
env=dict(os.environ,OMP_NUM_THREADS='1')
with tempfile.TemporaryDirectory() as td:
    t=pathlib.Path(td)
    d1=t/'a.dff'; d2=t/'b.dff'
    bits=fixtures.bits(1<<20,2)
    d1.write_bytes(dff([b'SLFT',b'SRGT'],bits))
    d2.write_bytes(dff([b'SLFT',b'SRGT'],tuple(bytes(1-x for x in c) for c in bits)))
    pcm=t/'c.wav'
    subprocess.run([sox,'-R','-n','-r','88200','-c','2','-b','32',str(pcm),
                    'synth','0.3','sine','1000','vol','0.25'],check=True,env=env,capture_output=True)
    def run(inputs,out,binary=sox):
        q=subprocess.run([binary,'-R','-D','-V4','--dsd-layout-loss','warn',
                          *(['--combine','sequence'] if len(inputs)>1 else []),
                          *map(str,inputs),'-r','88200','-t','raw','-e','signed','-b','32',str(out),
                          'highpass','200','sinc','100-20000'],env=env,capture_output=True)
        if q.returncode: raise AssertionError(q.stderr.decode())
        return out.read_bytes(),q.stderr.decode()
    individual={f:run([f],t/(f.stem+'.raw')) for f in (d1,d2,pcm)}
    solo={f:v[0] for f,v in individual.items()}
    if a.r15c:
        for f,(out,log) in individual.items():
            ref,_=run([f],t/(f.stem+'.ref.raw'),str(a.r15c.resolve()))
            assert len(ref)==len(out)
            # DSD64 -> 88200 identity reconstruction: ceil(1348/32).
            # Add literal reach and settle lengths printed by the paired effects.
            terms=re.findall(r'DSD zero-spill lane: \S+ \S+ (?:settle|reach|delay) \(.*?ahead=([0-9.e+]+) tail=([0-9.e+]+) rate=([0-9.e+]+)\)',log)
            zone=math.ceil(43+sum((float(x)+float(y))*88200/float(rate) for x,y,rate in terms)) if f.suffix=='.dff' else 0
            assert len(out)//8>2*zone, (f,zone)
            stop=len(out)-zone*8
            assert ref[zone*8:stop]==out[zone*8:stop],(f,zone)
            print('PASS R15-C interior',f.name,'zone',zone,'frames',len(out)//8)

    for i,segs in enumerate(((d1,d2),(pcm,d1),(d1,pcm),(d1,pcm,d2))):
        output,log=run(segs,t/f'seq{i}.raw')
        assert output==b''.join(solo[f] for f in segs),f'case {i}: independent segment words differ'
        assert log.count('DSD zero-spill lane: open')==sum(f.suffix=='.dff' for f in segs),f'case {i}: lane missing'
        print('PASS sequence',i,len(output)//8,'frames')
