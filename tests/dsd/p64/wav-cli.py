#!/usr/bin/env python3
"""DSD decode to native WAV, real descriptor operations with simulated errors."""
import hashlib, os, pathlib, struct, subprocess, sys
binary,work=map(pathlib.Path,sys.argv[1:3])
work.mkdir()
source=work/"source.dsf"
# 32768 native frames/lane, two physical 4096-byte blocks of synthetic idle.
n=32768
source.write_bytes(b"DSD "+struct.pack("<QQQ",28,92+8192,0)+
    b"fmt "+struct.pack("<QIIIIIIQII",52,1,0,2,2,2822400,1,n,4096,0)+
    b"data"+struct.pack("<Q",12+8192)+bytes([0x69])*8192)
good=True
for mode in ("control","space","header","payload"):
    for existing in (False,True,"symlink"):
        out=work/f"{mode}-{existing}.wav"
        sentinel=b"existing WAV destination before commit"
        target=out
        if existing=="symlink":
            target=work/f"{mode}-target.wav"
            target.write_bytes(sentinel)
            out.symlink_to(target.name)
        elif existing: out.write_bytes(sentinel)
        r=subprocess.run([str(binary),"--precision","64","--single-threaded",str(source),
                          "-r","48000","-e","floating-point","-b","64",str(out)],
                         env=dict(os.environ,P64_WAV_ERROR=mode),capture_output=True)
        if mode=="control":
            ok=r.returncode==0 and out.is_file()
        elif mode=="space":
            ok=r.returncode==2 and ((out.is_file() and out.read_bytes()==sentinel) if existing else not out.exists())
        else:
            ok=r.returncode==2 and not target.exists() and (existing!="symlink" or out.is_symlink())
        print(mode,existing,r.returncode,hashlib.sha256(out.read_bytes()).hexdigest() if out.is_file() else "-", "PASS" if ok else "FAIL")
        if not ok: print(r.stderr.decode(errors="replace"))
        good &= ok
sys.exit(not good)
