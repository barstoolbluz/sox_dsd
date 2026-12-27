#!/usr/bin/env python3
"""Physical DSD files; simulated host available-memory snapshot only."""
import hashlib, os, pathlib, struct, subprocess, sys, wave
binary, work, mem = map(pathlib.Path, sys.argv[1:4])
work.mkdir(); mem.mkdir()
assert work.stat().st_dev != mem.stat().st_dev
good=True
source=work/"input.wav"
with wave.open(str(source),"wb") as f:
    f.setnchannels(2); f.setsampwidth(4); f.setframerate(48000)
    f.writeframes(b"".join(struct.pack("<i",((i*13)%31-15)*1000000) for i in range(1026)))
for prec in ("32","64"):
    for ext in ("dsf","dff"):
        for auto in (False,True):
            for low in (False,True):
                tag=f"{prec}-{ext}-{auto}-{low}"
                tmp=mem/f"tmp-{tag}"; tmp.mkdir()
                out=mem/f"{tag}.{ext}"
                args=[str(binary),"--precision",prec,"--single-threaded","--temp",str(tmp)]
                if auto: args+=["--auto-headroom"]
                r=subprocess.run(args+[str(source),"-r","dsd64",str(out)],capture_output=True,
                    env=dict(os.environ,P63_MEM_KB="1" if low else "1048576"))
                ok=(r.returncode==2 and not out.exists() and b"memory admission" in r.stderr) if low else r.returncode==0 and out.is_file()
                ok &= not any(tmp.iterdir())
                digest=hashlib.sha256(out.read_bytes()).hexdigest() if out.is_file() else "-"
                print(tag,r.returncode,digest,"PASS" if ok else "FAIL",flush=True)
                if not ok: print(r.stderr.decode(errors="replace"))
                good &= ok
sys.exit(not good)
