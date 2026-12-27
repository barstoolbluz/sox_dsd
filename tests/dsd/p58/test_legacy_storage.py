"""Actual short-job capacities, and count-only long-job arithmetic.
No previously accepted census or performance campaign."""
import importlib.util, pathlib, subprocess, sys
p=pathlib.Path(__file__).with_name("legacy-storage.py")
spec=importlib.util.spec_from_file_location("storage",p)
m=importlib.util.module_from_spec(spec);spec.loader.exec_module(m)
planner,live=sys.argv[1:3]
# These are new controls of the exact legacy gain and per-job formula.
for src,dst,dft,n in ((48001,88200,8,5000),(4001,88200,10,1024),
        (1000,88200,8,513),(47,88200,8,7),(179,88200,8,13),
        (88200,2822400,8,513),(176400,45158400,8,127),
        (48000,88200,16,5000),(192000,88200,8,5000),(88200,88200,8,13)):
    r=m.storage(planner,src,dst,dft,n,1,1,False)
    actual=list(map(int,subprocess.check_output([live,str(src),str(dst),str(dft),str(n)],text=True).split()))
    assert actual[:4]==[src,dst,dft,n]
    caps=r["cap_bytes"]
    assert actual[5]<=sum(caps) and actual[6]<=sum(caps)+max(caps,default=0),(actual,r)
    print("actual FIFO",src,dst,dft,n,"observed",actual[5:],"bound",sum(caps),sum(caps)+max(caps,default=0),flush=True)
for src in (47,179,48001,48000,44100,0xffffffff):
    day=m.job(planner,src,88200,2822400,16,src*86400,2,2,True)
    two=m.job(planner,src,88200,2822400,16,src*172800,2,2,True)
    unk=m.job(planner,src,88200,2822400,16,None,2,2,True)
    assert two["source_extent_bound"]==src*172800
    assert two["spool_disk_bytes"]==2*day["spool_disk_bytes"]
    assert two["source"]["positive_drift"]>=day["source"]["positive_drift"]
    if src in (48000,44100):
        assert unk["source_extent_bound"] is None and unk["spool_disk_bytes"] is None
        assert day["source"]["positive_drift"]==day["source"]["negative_drift"]==0
    else:
        assert unk["source_extent_bound"]==day["source_extent_bound"]
        assert unk["source"]==day["source"]
    assert not day["whole_job_admitted"] and not two["whole_job_admitted"]
    print("extent",src,"24h drift",day["source"]["positive_drift"],day["source"]["negative_drift"],
          "48h drift",two["source"]["positive_drift"],two["source"]["negative_drift"],
          "24h spool",day["spool_disk_bytes"],"48h spool",two["spool_disk_bytes"],flush=True)
# Very long known input is not subject to the 24h cap; arithmetic limits
# may still reject an impossible count or signed file offset.
known=m.job(planner,179,88200,2822400,16,10**12,2,2,True)
assert known["source_extent_bound"]==10**12 and known["source"]["positive_drift"]>4
print("long known",known["source"]["positive_drift"],known["requested_SRC_bytes"],flush=True)
# Arithmetic controls, explicitly fictional external bounds, not a claim
# about this machine or the owner's pinned runtime.
external={k:0 for k in m.REQUIRED}
external.update(disk_available=10**15,simultaneous_threads=8,physical_cores=8)
r=m.job(planner,48001,88200,2822400,16,48001*86400,2,2,True)
assert m.compose_budget(r,{})["status"]=="INCOMPLETE"
assert m.compose_budget(r,external)["status"]=="WITHIN_DECLARED_BOUNDS"
assert m.compose_budget(r,dict(external,cgroup_file_cache=32*1024**3))["status"]=="OVER_OR_INVALID"
assert m.compose_budget(r,dict(external,disk_available=1))["status"]=="OVER_OR_INVALID"
assert m.compose_budget(r,dict(external,simultaneous_threads=49))["status"]=="OVER_OR_INVALID"
assert m.compose_budget(r,dict(external,physical_cores=17))["status"]=="OVER_OR_INVALID"
assert m.compose_budget(m.job(planner,48000,88200,2822400,16,None,2,2,True),external)["status"]=="INCOMPLETE"
print("budget arithmetic controls: 7 PASS (external bounds fictional)")
