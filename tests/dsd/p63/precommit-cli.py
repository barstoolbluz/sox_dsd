#!/usr/bin/env python3
"""Known native extent must refuse before overwriting a tmpfs destination."""
import os, pathlib, subprocess, sys, wave
binary, work, mem=map(pathlib.Path,sys.argv[1:4])
work.mkdir();mem.mkdir()
source=work/"input.wav"
with wave.open(str(source),"wb") as f:
    f.setnchannels(2);f.setsampwidth(4);f.setframerate(48000)
    f.writeframes(bytes(513*2*4))
good=True
for ext in ("dsf","dff"):
    for auto in (False,True):
        out=mem/f"existing-{auto}.{ext}"
        sentinel=b"existing output before commit"
        out.write_bytes(sentinel)
        tmp=mem/f"tmp-{auto}-{ext}";tmp.mkdir()
        args=[str(binary),"--precision","64","--single-threaded","--temp",str(tmp)]
        if auto: args+=["--auto-headroom"]
        r=subprocess.run(args+[str(source),"-r","dsd64",str(out)],capture_output=True,
                         env=dict(os.environ,P63_MEM_KB="1"))
        ok=r.returncode==2 and out.is_file() and out.read_bytes()==sentinel and not any(tmp.iterdir()) and b"memory admission" in r.stderr
        print(ext,auto,r.returncode,"PASS" if ok else "FAIL")
        good &= ok
sys.exit(not good)
