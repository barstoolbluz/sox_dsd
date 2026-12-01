#!/usr/bin/env python3
"""Native integration parity with the immutable R16 binary as oracle.
Correctness screen, not an owner-approved performance manifest."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time


def require(condition, detail):
    if not condition:
        raise RuntimeError(detail)


def sha(data):
    return hashlib.sha256(data).hexdigest()


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--r16-root', type=Path, required=True)
    ap.add_argument('--unit', type=Path, required=True)
    ap.add_argument('--out', type=Path, required=True)
    ap.add_argument('--controller',type=int,choices=(0,1))
    args = ap.parse_args()
    require(not sys.flags.optimize, 'Python -O is prohibited')
    sys.path.insert(0, str(args.r16_root.resolve() / 'r16'))
    import native as ref
    import numpy as np
    b = ref.b
    require(np.__version__ == '2.3.5' and sys.byteorder == 'little', 'pinned fixture environment required')
    binary = args.r16_root / 'r16/bin/full.so'
    require(sha(binary.read_bytes()) == 'e33660958d4bce623642cbca5c6250265f77aac56606683cfdb00b0a86b8b287', 'reference binary mismatch')
    lib = b.library(binary)
    lib.beam12_speculative_backend.restype = b.C.c_char_p
    require(b'avx512' in lib.beam12_speculative_backend(), 'reference full backend unavailable')
    oracle = ref.wrapper(lib, 0)
    args.out.parent.mkdir(parents=True, exist_ok=True)
    subprocess.run([str(args.unit), '--negative'], check=True)
    receipt = dict(reference_sha256=sha(binary.read_bytes()), unit_sha256=sha(args.unit.read_bytes()), numpy=np.__version__, rate=b.FS, cpus=sorted(os.sched_getaffinity(0)), rows=[])
    with tempfile.TemporaryDirectory() as d:
        inp, out, st = (Path(d) / f for f in ('input','bits','state'))
        def check(cid, label, x, n, continuation, modes):
            p, _ = ref.frozen(b.BYID[cid], **ref.OPTS)
            x = np.ascontiguousarray(x, dtype='<f8')
            xx = x if continuation else np.concatenate((x, np.zeros(63)))
            s = b.init(lib)
            y, status = b.process(oracle, p, s, xx, n)
            require(status == 0 and len(y) == n, (label, status))
            expected = b.snap(s)
            inp.write_bytes(x.tobytes())
            row = dict(controller=cid, fixture=label, samples=n, continuation=continuation, input_sha256=sha(x.tobytes()), packed_sha256=sha(np.packbits(y>0, bitorder='big').tobytes()), state_sha256=sha(b.canon(expected)), modes=[])
            for workers, scalar, seed in modes:
                t = time.monotonic()
                v = subprocess.run([str(args.unit),str(inp),str(out),str(st),str(n),str(ref.CID.index(cid)),str(workers),str(scalar),str(seed),str(int(continuation))], check=True, text=True, capture_output=True)
                actual = np.frombuffer(out.read_bytes(), dtype=np.int8)
                state = b.State.from_buffer_copy(st.read_bytes())
                require(np.array_equal(y, actual), (cid,label,n,workers,scalar,seed,'bits',np.flatnonzero(y!=actual)[:8]))
                require(b.snap(state)==expected, (cid,label,n,workers,scalar,seed,'state',[(k,expected[k],b.snap(state)[k]) for k in expected if expected[k]!=b.snap(state)[k]]))
                backend, lo, hi, calls = v.stdout.strip().split()
                row['modes'].append(dict(workers=workers, scalar=scalar, partition_seed=seed, backend=backend, effective_min=int(lo),effective_max=int(hi),eligible_calls=int(calls), wall_seconds=time.monotonic()-t))
            receipt['rows'].append(row)
            args.out.write_text(json.dumps(receipt, indent=2)+'\n')
            print(cid[:12],label,n,len(modes),'PASS',flush=True)
        for cid in ref.CID if args.controller is None else [ref.CID[args.controller]]:
            for spec in ref.EST+ref.FRESH:
                x=ref.fixture_bytes((cid,*spec), 98304)
                check(cid, list(spec), x, 98304, True, [(w,0,11+w) for w in range(4)]+[(0,0,0)])
                check(cid, list(spec)+['scalar'], x[:1024+63],1024,True,[(0,1,17)])
            for n in (0,1,31,32,33,63,64,65,32767,32768,32769,32830,32831,32832,65553):
                x = ref.fixture('tone', .5, 7313, 20261129)[:n]
                check(cid, 'finite-EOF',x,n,False,[(0,0,0),(3,0,79)] + ([(0,1,31)] if n<100 else []))
            for n in (32769,32830,32831,32832):
                x=ref.fixture('noise',.5,0,20261129)[:n+63]
                check(cid,'diagnostic-EOF',x,n,True,[(0,0,0),(3,0,23)])
    print('PASS:',len(receipt['rows']),'fixture/length cases',flush=True)

if __name__=='__main__':
    main()
