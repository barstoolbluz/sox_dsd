#!/usr/bin/env python3
"""Known native WAV source: reject an insufficient spool before encoder startup."""
import os, pathlib, subprocess, sys, wave
binary,dest=map(pathlib.Path,sys.argv[1:3]);dest.mkdir()
tmp=dest/"tmp";tmp.mkdir()
source=dest/"known.wav";output=dest/"output.dsf"
with wave.open(str(source),"wb") as f:
    f.setnchannels(2);f.setsampwidth(4);f.setframerate(48000);f.writeframes(bytes(513*2*4))
env=os.environ.copy()
# Less than the enforced native source extent but enough for a single
# small input block. No huge allocation, no duration limit.
env["P59_TEST_DISK_LIMIT"]="4096"
env["P59_TEST_AVAILABLE_BLOCKS"]="1"
r=subprocess.run([str(binary),"--precision","64","--single-threaded","--temp",str(tmp),
                  "--auto-headroom",str(source),"-r","dsd64",str(output)],env=env,capture_output=True)
print(r.returncode,output.exists(),list(tmp.iterdir()),r.stderr.decode(errors="replace"))
good=(r.returncode==2 and not output.exists() and not any(tmp.iterdir()) and
      b"known source-rate binary64 spool exceeds available disk before encoder startup" in r.stderr)
# Do not eagerly allocate the whole known extent on a memory-backed filesystem.
# Only one input block (256 stereo binary64 frames) may be physically reserved
# at once; DSF output reservation needs at most two 4096-byte lane blocks.
env.pop("P59_TEST_DISK_LIMIT")
env.pop("P59_TEST_AVAILABLE_BLOCKS")
env["P59_TEST_MAX_ALLOCATION"]="8192"
r=subprocess.run([str(binary),"--precision","64","--single-threaded","--temp",str(tmp),
                  "--auto-headroom",str(source),"-r","dsd64",str(output)],env=env,capture_output=True)
print("incremental allocation",r.returncode,output.exists(),list(tmp.iterdir()),r.stderr.decode(errors="replace"))
good &= r.returncode==0 and output.exists() and not any(tmp.iterdir())
sys.exit(not good)
