"""Physical CLI input, output and spool. Only the extra-byte error is injected."""
import pathlib, subprocess, sys, struct, wave
exe, control, dest = map(pathlib.Path, sys.argv[1:4])
dest.mkdir()
temp=dest/"temp"
temp.mkdir()
good=True
for ch in (1,2):
    src=dest/("input-%d.wav"%ch)
    with wave.open(str(src),"wb") as f:
        f.setnchannels(ch); f.setsampwidth(4); f.setframerate(48000)
        f.writeframes(b"".join(struct.pack("<i",((i*13)%31-15)*1000000)
                              for i in range(513*ch)))
    for inject, binary in ((False,control),(True,exe)):
        out=dest/("output-%d-%d.dsf"%(ch,inject))
        r=subprocess.run([str(binary),"--precision","64","--single-threaded",
            "--temp",str(temp),"--auto-headroom",str(src),"-r","dsd64",str(out)],
            capture_output=True)
        ok=(r.returncode==2 and not out.exists()) if inject else (r.returncode==0 and out.is_file())
        ok=ok and not any(temp.iterdir())
        print(ch,inject,"exit",r.returncode,"output",out.exists(),"empty temp",
              not any(temp.iterdir()),"PASS" if ok else "FAIL",flush=True)
        print(r.stderr.decode(errors="replace"))
        good &= ok
sys.exit(not good)
