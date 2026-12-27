#!/usr/bin/env python3
"""Known native transcode extent uses both exact clock conversions."""
import os,pathlib,subprocess,sys,wave,struct,hashlib
binary,dest=map(pathlib.Path,sys.argv[1:3])
dest.mkdir(); tmp=dest/"tmp";tmp.mkdir()
wav=dest/"input.wav";src=dest/"input.dsf"
with wave.open(str(wav),"wb") as f:
    f.setnchannels(2);f.setsampwidth(4);f.setframerate(48000)
    f.writeframes(b"".join(struct.pack("<i",((i*13)%31-15)*1000000) for i in range(513*2)))
subprocess.run([str(binary),"--precision","64","--single-threaded",str(wav),
                "-r","dsd64",str(src)],check=True)
pcm=(struct.unpack_from("<Q",src.read_bytes(),64)[0]+16)//32
assert pcm==943,pcm
native=pcm*64
spool_blocks=(pcm*16+4095)//4096
good=True
for ext in ("dsf","dff"):
    payload=(native+32767)//32768*8192 if ext=="dsf" else (native+7)//8*2
    output_blocks=(payload+(92 if ext=="dsf" else 144)+4095)//4096
    for case,auto,budget,reject in (
            ("combined-exact",True,spool_blocks+output_blocks,False),
            ("combined-short",True,spool_blocks+output_blocks-1,True),
            ("fixed-exact",False,output_blocks,False),
            ("fixed-short",False,output_blocks-1,True)):
        out=dest/f"{case}.{ext}"
        env=dict(os.environ,P60_SPOOL_BLOCKS=str(budget),P60_OUTPUT_BLOCKS=str(budget))
        args=[str(binary),"--precision","64","--single-threaded","--temp",str(tmp)]
        if auto:args+=["--auto-headroom"]
        r=subprocess.run(args+[str(src),"-r","dsd128",str(out)],env=env,capture_output=True)
        ok=(r.returncode==2 and not out.exists() and
            b"disk admission before coordinator startup" in r.stderr) if reject else (
            r.returncode==0 and out.is_file())
        ok &= not any(tmp.iterdir())
        digest=hashlib.sha256(out.read_bytes()).hexdigest() if out.is_file() else "-"
        print(ext,case,r.returncode,digest,"PASS" if ok else "FAIL",flush=True)
        if reject or not ok:print(r.stderr.decode(errors="replace").strip())
        good &= ok
sys.exit(not good)
