#!/usr/bin/env python3
"""Actual output descriptor has insufficient space, or header allocation fails."""
import os,pathlib,subprocess,sys,wave
binary,dest=map(pathlib.Path,sys.argv[1:3])
dest.mkdir();tmp=dest/"temp";tmp.mkdir()
good=True
for frames in (0,513):
    src=dest/f"input-{frames}.wav"
    with wave.open(str(src),"wb") as f:
        f.setnchannels(2);f.setsampwidth(4);f.setframerate(48000)
        f.writeframes(bytes(frames*8))
    for precision in (32,64):
        for ext in ("dsf","dff"):
            for case in ("header","late","normal"):
                if precision==32 and case=="late": continue
                for existing in (False,True):
                    if case=="normal" and existing: continue
                    out=dest/f"{frames}-{precision}-{ext}-{case}-{existing}.{ext}"
                    sentinel=b"old contents"
                    if existing: out.write_bytes(sentinel)
                    env=os.environ.copy()
                    if case=="header":env["P60_FAIL_HEADER"]="1"
                    if case=="late":env["P60_LATE_OUTPUT_BLOCKS"]="0"
                    r=subprocess.run([str(binary),"--precision",str(precision),
                                      "--single-threaded","--temp",str(tmp),
                                      str(src),"-r","dsd64",str(out)],env=env,capture_output=True)
                    if case=="late":
                        ok=(r.returncode==2 and b"disk admission" in r.stderr and
                            (out.read_bytes()==sentinel if existing and out.is_file() else
                             not existing and not out.exists()))
                    elif case=="header":
                        ok=r.returncode==2 and b"disk reservation failed" in r.stderr and not out.exists()
                    else:ok=r.returncode==0 and out.is_file()
                    ok &= not any(tmp.iterdir())
                    print(frames,precision,ext,case,existing,r.returncode,out.exists(),
                          "PASS" if ok else "FAIL",flush=True)
                    if not ok or case!="normal":print(r.stderr.decode(errors="replace").strip())
                    good &= ok
sys.exit(not good)
