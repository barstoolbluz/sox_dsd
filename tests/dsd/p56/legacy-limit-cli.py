#!/usr/bin/env python3
"""Use a real legacy CLI with only the effect input counter seeded.
The regular-file output and temporary directory are physical."""
import pathlib
import subprocess
import sys
import struct
import wave

exe, unseeded, dest = map(pathlib.Path, sys.argv[1:4])
dest.mkdir()
temp=dest/"temp"
temp.mkdir()
payload=b"".join(struct.pack("<i", ((i*13)%31-15)*1000000) for i in range(513))
message=b"unknown-length legacy input exceeds the 24-hour storage limit"
failures=0
def run(name, binary, rate, auto=False, known=False, reject=False, channels=1):
    global failures
    out=dest/(name+".dsf")
    args=[str(binary),"--precision","32","--single-threaded","--temp",str(temp)]
    if auto: args+=["--auto-headroom"]
    if known:
        wav=dest/(name+".wav")
        with wave.open(str(wav),"wb") as f:
            f.setnchannels(channels);f.setsampwidth(4);f.setframerate(rate);f.writeframes(payload*channels)
        args+=[str(wav)]
    else:
        args+=["-t","raw","-r",str(rate),"-e","signed-integer","-b","32","-c",str(channels),"-"]
    args+=["-r","dsd64",str(out)]
    r=subprocess.run(args,input=None if known else payload*channels,capture_output=True)
    good=(r.returncode==2 and not out.exists() and message in r.stderr) if reject else (
        r.returncode==0 and out.is_file() and out.stat().st_size>0)
    good=good and not any(temp.iterdir())
    print(name,"status",r.returncode,"output",out.exists(),"empty-temp",not any(temp.iterdir()),"pass",good)
    if r.stderr: print(r.stderr.decode(errors="replace").rstrip())
    failures+=not good
for auto in (False,True):
    run("refusal-"+str(auto),exe,48001,auto=auto,reject=True)
    run("ordinary-"+str(auto),unseeded,48001,auto=auto)
run("known",exe,48001,known=True)
for auto in (False,True):
    run("stereo-refusal-"+str(auto),exe,48001,auto=auto,reject=True,channels=2)
for rate in (44100,48000,88200,96000):
    run("family-"+str(rate),exe,rate)
sys.exit(bool(failures))
