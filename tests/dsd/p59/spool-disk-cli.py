#!/usr/bin/env python3
"""Real spool/output files; only the allocation operation's budget is injected."""
import hashlib, os, pathlib, struct, subprocess, sys, wave
binary, dest = map(pathlib.Path, sys.argv[1:3])
dest.mkdir()
tmp=dest/"temp"
tmp.mkdir()
fail=0
for precision in (32,64):
    for rate,known in (((44100,False),(48000,False),(48001,False),(48001,True))
                       if precision==32 else ((44100,True),(48000,True),(48001,True))):
        for channels in (1,2):
            name=f"{precision}-{rate}-{known}-{channels}"
            payload=b"".join(struct.pack("<i",((i*13)%31-15)*1000000) for i in range(513*channels))
            args=[str(binary),"--precision",str(precision),"--single-threaded","--temp",str(tmp),"--auto-headroom"]
            if known:
                src=dest/(name+".wav")
                with wave.open(str(src),"wb") as f:
                    f.setnchannels(channels);f.setsampwidth(4);f.setframerate(rate);f.writeframes(payload)
                args+=[str(src)]
            else:
                args+=["-t","raw","-r",str(rate),"-e","signed-integer","-b","32","-c",str(channels),"-"]
            for reject in (False,True):
                out=dest/(name+f"-{reject}.dsf")
                env=os.environ.copy()
                env.pop("P59_TEST_DISK_LIMIT",None)
                if reject: env["P59_TEST_DISK_LIMIT"]="64"
                r=subprocess.run(args+["-r","dsd64",str(out)],input=None if known else payload,
                                 env=env,capture_output=True)
                good=(r.returncode==2 and not out.exists() and b"disk reservation failed" in r.stderr) if reject else (
                    r.returncode==0 and out.is_file())
                good &= not any(tmp.iterdir())
                digest=hashlib.sha256(out.read_bytes()).hexdigest() if out.is_file() else "-"
                print(name,reject,r.returncode,digest,"PASS" if good else "FAIL",flush=True)
                if reject: print(r.stderr.decode(errors="replace").strip())
                fail+=not good
sys.exit(bool(fail))
