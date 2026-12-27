#!/usr/bin/env python3
"""Per-job requested-allocation bound for the historical paced legacy SRC.
Independent integer arithmetic; never changes the phase clock or admits a
job in production. Refuse to report a whole-job pass without external bounds.
"""
from fractions import Fraction
import argparse, json, subprocess

U64=(1<<64)-1
I64=(1<<63)-1
ROLES={(88200,2822400),(176400,5644800),(352800,11289600),
       (352800,22579200),(176400,22579200),(705600,45158400),(176400,45158400)}

def ceil(x):
    return -(-x.numerator//x.denominator)

def storage(exe,src,dst,minimum,frames,lanes,concurrent,auto,delivery_hold=0):
    rows=subprocess.check_output([exe,str(src),str(dst),str(minimum)],text=True).splitlines()
    tag,a,b,m,ctx,stage,refl,coef,raw,pad=rows[0].split()
    assert tag=="plan" and (int(a),int(b),int(m))==(src,dst,minimum)
    ctx,stage,refl,coef,raw,pad=map(int,(ctx,stage,refl,coef,raw,pad))
    raw*=8
    assert 0<len(rows)<=20
    if src==dst:
        assert len(rows)==1
        return dict(requested=lanes*ctx,positive_drift=0,negative_drift=0,gain=str(Fraction(1)),
                    coefficient_bytes=0,raw_bytes=0,cache_bytes=0,cap_bytes=[],padding_limit=pad,
                    padding_frames=0,padding_count_ok=True,padding_work_bytes=0,padding_stack_bytes=0)
    stages=[]
    for row in rows[1:]:
        tag,kind,*values=row.split()
        assert tag=="stage"
        n,d,pre,post,D,taps,remL,remM=map(int,values)
        stages.append((kind,n,d,pre,post,D,taps,remL,remM))
    assert stages
    nominal=Fraction(dst,src)
    actual=Fraction(1)
    for _,n,d,*_ in stages: actual*=Fraction(n,d)
    if frames is None:
        assert actual==nominal,"unknown input needs finite duration or exact gain"
        surplus=deficit=0
    else:
        diff=(actual-nominal)*frames
        surplus=ceil(max(diff,0));deficit=ceil(max(-diff,0))
    # Invert the real stage ratios through the finite target. The C
    # implementation uses checked 64-bit division; Python integers
    # independently retain the exact result. The old threshold allows
    # the final complete 128-frame batch, including when equal to it.
    padding_arithmetic_ok=True
    if frames is None:
        # Exact gain for an exempt unknown-length source. Each inverse
        # ceil loses less than one word; twice the old support bound plus
        # one nominal inverse step bounds all such rounding losses.
        limit=2*pad+ceil(1/nominal)+2
        padding_count_ok=None
    elif not frames:
        limit=0
        padding_count_ok=True
    else:
        need=ceil(frames*nominal)
        for kind,n,d,pre,post,D,taps,remL,remM in reversed(stages):
            inv=ceil(Fraction(d,n))
            loss=D+d+n+4 if kind=="dft" else post+inv+2
            need=ceil(Fraction(need*d,n))+loss
            padding_arithmetic_ok &= need<=U64
        limit=max(pad,need-frames)
        padding_arithmetic_ok &= limit<=U64-128
        padding_count_ok=None  # set below using the complete last batch
    padding_frames=(limit//128+1)*128 if limit else 0
    if frames is not None:
        padding_count_ok=padding_arithmetic_ok and frames+padding_frames<=I64
    padding_work_bytes=lanes*padding_frames*8
    # No full padding buffer exists. A zero block is submitted only after
    # all available final FIFO words have been drained. For a deferred
    # final DFT the drive has also exhausted its eligible transforms.
    # Thus the same 128-frame stage recurrence covers *every* pad block,
    # however many blocks the finite target needs. Charge its actual
    # local double[128] separately (conservative if already in stack).
    padding_stack_bytes=concurrent*128*8 if padding_frames else 0
    # Source role: positive drift persists until the caller's finite target.
    # Downstream clock is exact. delivery_hold covers external finite
    # target's independent rounding in the legacy composite.
    hold=surplus+delivery_hold
    B=Q=128;bias=0;H=[];cache=0;deferred=False
    for i,(kind,n,d,pre,post,D,taps,remL,remM) in enumerate(stages):
        gain=Fraction(n,d);e=0
        if kind=="dft":
            K=D-taps+1
            assert D>0 and D<=(1<<31)-1 and K>=max(n,d)
            assert 0<=remL<n and 0<=remM<d
            if n&(n-1)==0:
                assert remL==0 and D%n==K%n==0 and D//n>=2
            e=ceil(Fraction(n+d-2,d))
            R=max(pre,ceil(Fraction(D,n))-1)
            coef+=D*8;raw=max(raw,taps*8);cache=max(cache,D*20)
            if i==len(stages)-1 and dst>64*src:
                # Deferred stage accumulates surplus at its input, not its
                # single-block output. Convert all holdback up to input frames.
                R=max(R,pre+bias+ceil(Fraction((e+1)*d,n)))
                R+=ceil(Fraction(hold*d,n))
                H.extend([R+Q,D]);deferred=True;break
            loops=(R+B)//(K//n)
            b=min(loops*ceil(Fraction(K,d)),ceil((R+B)*gain)+e)
            q=b+D if loops else 0
        elif kind=="half":
            assert n==1 and d==2
            R=max(pre,post);b=q=ceil(Fraction(R+B-post,2))
        else:
            assert kind=="poly" and post>=ceil(1/gain)-1
            R=max(pre,post)
            X=R+B-post;b=ceil(X*gain)+1;q=b+1;e=ceil(gain)
            assert max(X,b,q)<(1<<31)-1
        H.append(R+Q)
        bias=ceil((bias+pre)*gain)+e
        B,Q=b,q
    if not deferred: H.append(bias+1+Q+hold)
    caps=[]
    for i,h in enumerate(H):
        need=8*h+(0 if deferred and i==len(H)-1 else 16384)
        cap=1<<(max(16384,need)-1).bit_length()
        caps.append(cap)
    meta=ctx+(len(stages)+1)*stage+refl
    # All lane FIFOs; during simultaneous reallocs each lane may have
    # one old allocation live. AUTO can retain both old/new coefficient
    # banks while replacing contexts, but never two complete context arrays.
    requested=lanes*(sum(caps)+meta)+concurrent*max(caps)+(2 if auto and lanes>1 else 1)*coef+raw+cache+padding_stack_bytes
    return dict(requested=requested,positive_drift=surplus,negative_drift=deficit,
        gain=str(actual),coefficient_bytes=coef,raw_bytes=raw,cache_bytes=cache,
        cap_bytes=caps,padding_limit=pad,padding_frames=padding_frames,
        padding_count_ok=padding_count_ok,padding_work_bytes=padding_work_bytes,
        padding_stack_bytes=padding_stack_bytes)

def job(exe,src,working,native,minimum,frames,lanes,concurrent,auto):
    assert (working,native) in ROLES and 1<=src<=0xffffffff
    assert 1<=concurrent<=lanes<=64
    assert frames is None or 0<=frames<=U64
    originally_unknown=frames is None
    if frames is None:
        odd=src
        while odd%2==0: odd//=2
        if odd not in (375,11025): frames=src*86400
    working_frames=None if frames is None else ceil(Fraction(frames*working,src))
    a=storage(exe,src,working,minimum,frames,lanes,concurrent,auto)
    b=storage(exe,working,native,minimum,working_frames,lanes,concurrent,auto,
              ceil(Fraction(2*native,working))+2)
    assert b["positive_drift"]==b["negative_drift"]==0
    # Signed input count and file offset checks are independent of duration.
    native_frames=None if frames is None else (2*frames*native+src)//(2*src)
    spool=None if auto and frames is None else (4*lanes*frames if auto else 0)
    dsf_data=None if native_frames is None else ceil(Fraction(native_frames,32768))*4096*lanes
    count_ok=None if frames is None else (frames*lanes<=U64 and native_frames*lanes<=U64
        and frames<=I64 and working_frames<=I64 and (not auto or frames*4<=I64)
        and dsf_data+92<=I64 and a["padding_count_ok"] and b["padding_count_ok"])
    return dict(src=src,working=working,native=native,minimum=minimum,
        declared_unknown=originally_unknown,source_extent_bound=frames,
        lanes=lanes,concurrent_realloc_lanes=concurrent,source=a,interpolator=b,
        requested_SRC_bytes=a["requested"]+b["requested"],
        padding_work_bytes=a["padding_work_bytes"]+b["padding_work_bytes"],
        padding_stack_bytes=a["padding_stack_bytes"]+b["padding_stack_bytes"],
        spool_disk_bytes=spool,
        dsf_audio_disk_bytes=dsf_data,known_extent_arithmetic_ok=count_ok,
        whole_job_admitted=False,missing=["effects/controller heap and other allocations",
          "codec and writer buffers","allocator metadata and fragmentation","thread stack and TLS",
          "disk free space and cgroup file-cache policy","actual pinned compiler/topology"])

# These are external upper bounds, not observations or arbitrary allowances.
# No unknown field is treated as zero. File cache includes both spool and
# writer, including dirty pages and filesystem metadata charged to cgroup.
REQUIRED=("non_SRC_heap", "allocator_overhead", "thread_stack_TLS",
          "cgroup_file_cache", "other_cgroup_charge", "output_metadata_disk",
          "disk_available", "simultaneous_threads", "physical_cores")
def compose_p60(report, external):
    """Conditional bounds only: tmpfs storage is not regular file cache."""
    missing=[]
    def integer(obj,key,path=""):
        value=obj.get(key)
        if value is None:
            missing.append(path+key);return 0
        if type(value) is not int or value<0:raise ValueError(path+key)
        return value
    memory=integer(report,"requested_SRC_bytes","report.")
    for key in ("non_SRC_heap","codec_heap","writer_heap","allocator_overhead",
                "other_cgroup_charge","regular_file_cache"):
        memory+=integer(external,key)
    budget=integer(external,"memory_available")
    cores=integer(external,"physical_cores")
    groups=external.get("threads")
    threads=0
    if groups is None:missing.append("threads")
    elif not isinstance(groups,list):raise ValueError("threads")
    else:
        for i,group in enumerate(groups):
            if not isinstance(group,dict):raise ValueError("threads")
            path=f"threads[{i}]."
            count=integer(group,"count",path)
            threads+=count
            memory+=count*sum(integer(group,k,path) for k in ("stack","guard","tls"))
    spool=integer(report,"spool_disk_bytes","report.")
    output=integer(report,"dsf_audio_disk_bytes","report.")+integer(external,"output_metadata_disk")
    counts=report.get("known_extent_arithmetic_ok")
    if counts is None:missing.append("finite disk extent or enforced streaming byte quotas")
    elif type(counts) is not bool:raise ValueError("known_extent_arithmetic_ok")
    fs=external.get("filesystems")
    if fs is None:missing.append("filesystems");fs={}
    if not isinstance(fs,dict):raise ValueError("filesystems")
    allocations={}
    for role,amount in (("spool",spool),("output",output)):
        name=external.get(role+"_fs")
        if name is None and role=="spool" and report.get("spool_disk_bytes")==0:
            continue
        if not isinstance(name,str) or name not in fs:
            missing.append(role+"_fs");continue
        record=fs[name];path=f"filesystems.{name}."
        block=integer(record,"block_bytes",path)
        if block==0:
            if record.get("block_bytes") is not None:raise ValueError(path+"block_bytes")
            continue
        # Each file costs an independently rounded allocation.
        allocations[name]=allocations.get(name,0)+((amount+block-1)//block)*block
    disks={}
    for name,record in fs.items():
        path=f"filesystems.{name}."
        required=allocations.get(name,0)+integer(record,"other_disk_bytes",path)
        available=integer(record,"available_bytes",path)
        backed=record.get("memory_backed")
        if backed is None:missing.append(path+"memory_backed")
        elif type(backed) is not bool:raise ValueError(path+"memory_backed")
        elif backed:memory+=required
        disks[name]=dict(required_bytes=required,available_bytes=available,
                         within=required<=available)
    if missing:return dict(status="INCOMPLETE",missing=sorted(set(missing)))
    checks=dict(counts=counts,memory=memory<=min(budget,32*1024**3),
        disk=all(d["within"] for d in disks.values()),threads=1<=threads<=48,
        cores=1<=cores<=16)
    return dict(status="WITHIN_DECLARED_BOUNDS" if all(checks.values()) else "OVER_OR_INVALID",
        memory_bytes=memory,filesystems=disks,simultaneous_threads=threads,checks=checks,
        note="Conditional arithmetic only; no runtime admission or independently established bounds")

def compose_budget(report,external):
    if external.get("schema")=="p60":return compose_p60(report,external)
    absent=[k for k in REQUIRED if k not in external or external[k] is None]
    if absent:return dict(status="INCOMPLETE",missing=absent)
    for k in REQUIRED:
        if type(external[k]) is not int or external[k]<0: raise ValueError(k)
    if report["known_extent_arithmetic_ok"] is None:
        return dict(status="INCOMPLETE",missing=["finite disk extent or authorized streaming disk policy"])
    memory=report["requested_SRC_bytes"]+sum(external[k] for k in REQUIRED[:5])
    disk=report["spool_disk_bytes"]+report["dsf_audio_disk_bytes"]+external["output_metadata_disk"]
    checks=dict(counts=report["known_extent_arithmetic_ok"],
        memory=memory<=32*1024**3,disk=disk<=external["disk_available"],
        threads=1<=external["simultaneous_threads"]<=48,
        cores=1<=external["physical_cores"]<=16)
    return dict(status="WITHIN_DECLARED_BOUNDS" if all(checks.values()) else "OVER_OR_INVALID",
        memory_bytes=memory,disk_bytes=disk,checks=checks,
        note="Conditional arithmetic, not a production admission decision or measured upper bounds")

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("planner");p.add_argument("source",type=int)
    p.add_argument("working",type=int);p.add_argument("native",type=int)
    p.add_argument("dft_min",type=int)
    p.add_argument("frames",help="integer per-lane length or unknown")
    p.add_argument("lanes",type=int);p.add_argument("concurrent",type=int)
    p.add_argument("--auto",action="store_true")
    p.add_argument("--external-bounds",help="JSON of independently established upper bounds")
    a=p.parse_args()
    report=job(a.planner,a.source,a.working,a.native,a.dft_min,
          None if a.frames=="unknown" else int(a.frames),a.lanes,a.concurrent,a.auto)
    if a.external_bounds:
        with open(a.external_bounds) as f: report["conditional_budget"]=compose_budget(report,json.load(f))
    print(json.dumps(report,indent=2))
if __name__=="__main__":main()
