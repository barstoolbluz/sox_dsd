#!/usr/bin/env python3
"""Failing-first T2 historical DSD256 edge interior regression.

Pass the genuine R15 GCC 14.2 and candidate output WAVs for the original
stereo-sines.dsd256.decode-88200.pdefault case. See P71 EDGE.tsv for
the source-derived 933-frame edge bound and the locally reproduced hashes.
"""
import argparse, hashlib, importlib.util, pathlib
p=argparse.ArgumentParser(description=__doc__)
p.add_argument("baseline",type=pathlib.Path); p.add_argument("candidate",type=pathlib.Path)
a=p.parse_args()
spec=importlib.util.spec_from_file_location("pcm_parent",pathlib.Path(__file__).with_name("pcm-parent.py"))
m=importlib.util.module_from_spec(spec);spec.loader.exec_module(m)
b=a.baseline.read_bytes(); c=a.candidate.read_bytes()
# Bind the actual historical comparator, not a replacement fixture.
assert hashlib.sha256(b).hexdigest()== "569390e21cd7d003c47541a2b2d305764e59e6aa48751481380c97b36adff949"
bh,bf,bd=m.wav(b);ch,cf,cd=m.wav(c)
assert bh==ch and bf==cf and len(bd)==len(cd) and bf[5]==24
width=bf[4]; frames=len(bd)//width; edge=933
assert frames==176400
diff=[i for i in range(edge,frames-edge) if bd[i*width:(i+1)*width]!=cd[i*width:(i+1)*width]]
print("interior",len(diff),"frames",diff[:32])
raise SystemExit(bool(diff))
