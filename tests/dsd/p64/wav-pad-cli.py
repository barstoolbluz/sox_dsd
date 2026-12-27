#!/usr/bin/env python3
"""An odd mono PCM8 extent needs one final physical pad byte."""
import os,pathlib,struct,subprocess,sys,hashlib
binary,work=map(pathlib.Path,sys.argv[1:3])
work.mkdir()
source=work/"mono.dsf"
source.write_bytes(b"DSD "+struct.pack("<QQQ",28,92+4096,0)+
    b"fmt "+struct.pack("<QIIIIIIQII",52,1,0,1,1,2822400,1,32768,4096,0)+
    b"data"+struct.pack("<Q",12+4096)+bytes([0x69])*4096)
good=True
for mode in ("control","pad"):
    out=work/f"{mode}.wav"
    r=subprocess.run([str(binary),"--precision","64","--single-threaded","-D",str(source),
                      "-r","48000","-e","unsigned-integer","-b","8",str(out)],
                     env=dict(os.environ,P64_WAV_ERROR=mode),capture_output=True)
    ok=(r.returncode==0 and out.is_file()) if mode=="control" else r.returncode==2 and not out.exists()
    if mode=="control" and out.is_file():
        import wave
        with wave.open(str(out),"rb") as f: ok &= f.getnframes()%2==1
    print(mode,r.returncode,hashlib.sha256(out.read_bytes()).hexdigest() if out.is_file() else "-", "PASS" if ok else "FAIL")
    if not ok: print(r.stderr.decode(errors="replace"))
    good &= ok
sys.exit(not good)
