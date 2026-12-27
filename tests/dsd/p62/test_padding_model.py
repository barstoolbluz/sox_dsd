#!/usr/bin/env python3
"""Independent Python integer model versus the production C dry planner."""
import importlib.util
import pathlib
import subprocess
import sys
from fractions import Fraction

p=pathlib.Path(__file__).resolve().parents[1]/"p58"/"legacy-storage.py"
spec=importlib.util.spec_from_file_location("legacy",p)
legacy=importlib.util.module_from_spec(spec)
spec.loader.exec_module(legacy)
exe,c_exe=sys.argv[1:3]
def check(src,dst,minimum,n,lanes=1,concurrent=1,auto=False):
    m=legacy.storage(exe,src,dst,minimum,n,lanes,concurrent,auto)
    target=legacy.ceil(Fraction(n*dst,src))
    old,padding=map(int,subprocess.check_output(
        [c_exe,str(src),str(dst),str(minimum),str(n),str(target)],text=True).split())
    assert m["padding_frames"]==padding,(src,dst,minimum,n,m,padding)
    assert m["padding_count_ok"]==(n+padding<=legacy.I64 or src==dst)
    assert m["padding_work_bytes"]==lanes*padding*8
    assert m["padding_stack_bytes"]==concurrent*128*8 if src!=dst else m["padding_stack_bytes"]==0
    print(src,dst,minimum,n,old,padding,m["padding_count_ok"],
          m["padding_work_bytes"],m["padding_stack_bytes"],flush=True)
    return m
# The original P61 counterexample, exact/positive/negative gain, high
# source-clock endpoints and real intermediate rate families.
for src,dst,n in ((48002,88200,10**16),(48001,88200,10**16),
                  (44100,88200,513),(48000,88200,513),
                  (88200,88200,513),(181,88200,10**12),
                  (4294967295,88200,4294967295*86400),
                  (4294967294,88200,4294967294*86400),
                  (4294967295,88200,legacy.I64-2**35),
                  (4294967294,705600,legacy.I64-2**35)):
    for minimum in (8,10,16):
        check(src,dst,minimum,n,2,2,True)
# A whole-job arithmetic check must include both source and interpolator
# padding charges and cannot admit a padded count outside signed range.
j=legacy.job(exe,48002,88200,2822400,10,10**16,2,2,True)
assert j["padding_stack_bytes"]==4096
assert j["padding_work_bytes"]==j["source"]["padding_work_bytes"]+j["interpolator"]["padding_work_bytes"]
assert j["source"]["padding_frames"]>65536
print("PASS padding accounting")
# Use small synthetic arithmetic fixtures, not measured external bounds.
# Check that the existing byte composition includes the added batch
# charge, including when every other charge is the same.
j=legacy.job(exe,48002,88200,2822400,10,513,2,2,False)
bounds=dict(schema="p60",memory_available=32*1024**3,physical_cores=2,
    non_SRC_heap=1,codec_heap=1,writer_heap=1,allocator_overhead=1,
    other_cgroup_charge=1,regular_file_cache=1,
    threads=[dict(count=2,stack=1,guard=1,tls=1)],
    output_metadata_disk=92,output_fs="a",
    filesystems={"a":dict(block_bytes=4096,available_bytes=2**24,
        other_disk_bytes=0,memory_backed=True)})
admitted=legacy.compose_budget(j,bounds)
assert admitted["status"]=="WITHIN_DECLARED_BOUNDS"
bounds["memory_available"]=admitted["memory_bytes"]-1
assert legacy.compose_budget(j,bounds)["status"]=="OVER_OR_INVALID"
bounds["memory_available"]+=1
assert legacy.compose_budget(j,bounds)["status"]=="WITHIN_DECLARED_BOUNDS"
# Signed count overflow must be detected even though the input count
# alone fits. This is a count-only test, not a physical allocation.
r=check(4294967295,88200,16,legacy.I64-128)
assert not r["padding_count_ok"]
print("PASS conditional byte boundary and signed padded extent")
