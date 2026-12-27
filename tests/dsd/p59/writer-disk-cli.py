#!/usr/bin/env python3
"""Regular output files, both legacy and packed writers, final padding included."""
import hashlib, os, pathlib, struct, subprocess, sys, wave
binary, dest = map(pathlib.Path, sys.argv[1:3])
dest.mkdir()
fail=0
for precision in (32,64):
    for suffix in ("dsf","dff"):
        for ch in (1,2):
            for count in (7,1537):
                name=f"{precision}-{suffix}-{ch}-{count}"
                src=dest/(name+".wav")
                with wave.open(str(src),"wb") as f:
                    f.setnchannels(ch);f.setsampwidth(4);f.setframerate(48000)
                    f.writeframes(b"".join(struct.pack("<i",((i*13)%31-15)*1000000) for i in range(count*ch)))
                for reject in (False,True):
                    out=dest/(name+f"-{reject}."+suffix)
                    env=os.environ.copy()
                    env.pop("P59_TEST_DISK_LIMIT",None)
                    if reject: env["P59_TEST_DISK_LIMIT"]="128"
                    r=subprocess.run([str(binary),"--precision",str(precision),"--single-threaded",
                                      str(src),"-r","dsd64",str(out)],env=env,capture_output=True)
                    good=(r.returncode==2 and not out.exists() and b"disk reservation failed" in r.stderr and b"Unknown error -1" not in r.stderr) if reject else (
                        r.returncode==0 and out.is_file())
                    digest=hashlib.sha256(out.read_bytes()).hexdigest() if out.is_file() else "-"
                    print(name,reject,r.returncode,digest,"PASS" if good else "FAIL",flush=True)
                    if reject: print(r.stderr.decode(errors="replace").strip())
                    fail+=not good
sys.exit(bool(fail))
