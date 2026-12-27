"""Untimed real CLI: input is generated PCM, not music."""
import os, pathlib, re, struct, subprocess, sys, wave
exe,dest=map(pathlib.Path,sys.argv[1:3])
dest.mkdir()
limit=8
# The local topology fixture treats eight allowed logical CPUs as distinct.
# Owner real topology mode requires eight distinct physical cores.
assert len(os.sched_getaffinity(0))==limit
env=dict(os.environ,OMP_NUM_THREADS=str(limit),OMP_DYNAMIC="FALSE",OMP_WAIT_POLICY="PASSIVE")
for k in ("OMP_PROC_BIND","OMP_PLACES","OMP_THREAD_LIMIT","GOMP_CPU_AFFINITY"):
    env.pop(k,None)
good=True
for channels,threaded in ((2,True),(4,True),(2,False),(4,False),(1,True)):
    stem=f"{channels}-{int(threaded)}"
    src=dest/(stem+".wav")
    with wave.open(str(src),"wb") as f:
        f.setnchannels(channels);f.setsampwidth(4);f.setframerate(88200)
        f.writeframes(b"".join(struct.pack("<i",((i*13+c*17)%31-15)*1000000)
                              for i in range(5000) for c in range(channels)))
    out=dest/(stem+".dsf")
    args=[str(exe),"--precision","32","--multi-threaded" if threaded else "--single-threaded",
          "--encode","sdm7","--sdm7-workers","3",str(src),"-r","dsd64",str(out)]
    if channels==4: args[1:1]=["--dsd-layout","FL,FR,BL,BR"]
    r=subprocess.run(args,env=env,capture_output=True)
    msg=r.stderr.decode(errors="replace")
    print(stem,r.returncode,msg,flush=True)
    m=re.search(r"P58 team=(\d+) worker_peak=(\d+) combined=(\d+) created=(\d+) joined=(\d+) live=(\d+) flow_calls=(\d+)",msg)
    if not m or r.returncode or not out.is_file():
        good=False;continue
    team,peak,combined,created,joined,live,calls=map(int,m.groups())
    # No silent worker reduction; fixture requires actual eligible calls.
    expect_team=channels if threaded else 1
    expect_workers=channels*min(3,limit//channels-1) if threaded and channels>1 else 3
    ok=(team==expect_team and peak==expect_workers and combined<=limit and created==joined and live==0 and calls>0)
    print("PASS" if ok else "FAIL", "expected team",expect_team,"expected worker peak",expect_workers,flush=True)
    good &= ok
sys.exit(not good)
