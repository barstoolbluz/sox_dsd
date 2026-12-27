#!/usr/bin/env python3
"""Physical CLI, two real filesystems. Only free-block snapshots injected."""
import os, pathlib, struct, subprocess, sys, wave, hashlib
binary, dest, second = map(pathlib.Path, sys.argv[1:4])
dest.mkdir(); second.mkdir()
spool=dest/"tmp";spool.mkdir()
assert spool.stat().st_dev != second.stat().st_dev, "need two real filesystems"
good=True
for ch, frames in ((1,7),(2,513),(2,0)):
    source=dest/f"input-{ch}-{frames}.wav"
    with wave.open(str(source),"wb") as f:
        f.setnchannels(ch);f.setsampwidth(4);f.setframerate(48000)
        f.writeframes(b"".join(struct.pack("<i",((i*13)%31-15)*1000000)
                               for i in range(frames*ch)))
    native=(frames*2822400+24000)//48000
    spool_blocks=(frames*ch*8+4095)//4096
    for ext in ("dsf","dff"):
        data=((native+32767)//32768)*4096*ch if ext=="dsf" else ((native+7)//8)*ch
        # DFF maximum known header includes optional LSCO; these fixtures
        # have no LSCO and the extra 14 bytes do not cross a block boundary.
        size=data+92 if ext=="dsf" else data+(data&1)+136+4*ch
        output_blocks=(size+4095)//4096
        cases=[("same-exact",dest,True,spool_blocks+output_blocks,
                spool_blocks+output_blocks,False,False),
               ("different-exact",second,True,spool_blocks,output_blocks,False,False),
               ("different-short",second,True,spool_blocks,output_blocks-1,True,False),
               ("direct-short",dest,False,0,output_blocks-1,True,False),
               ("existing-short",dest,False,0,output_blocks-1,True,True)]
        if spool_blocks:
            cases += [("same-short",dest,True,spool_blocks+output_blocks-1,
                       spool_blocks+output_blocks-1,True,False)]
        for name,dir_,auto,s,o,reject,existing in cases:
            out=dir_/f"{ch}-{frames}-{name}.{ext}"
            sentinel=b"existing destination, untouched on preflight refusal"
            if existing: out.write_bytes(sentinel)
            env=dict(os.environ,P60_SPOOL_BLOCKS=str(s),P60_OUTPUT_BLOCKS=str(o))
            args=[str(binary),"--precision","64","--single-threaded","--temp",str(spool)]
            if auto: args+=["--auto-headroom"]
            r=subprocess.run(args+[str(source),"-r","dsd64",str(out)],env=env,capture_output=True)
            untouched=(out.is_file() and out.read_bytes()==sentinel) if existing else not out.exists()
            ok=(r.returncode==2 and untouched and b"disk admission" in r.stderr) if reject else (
                r.returncode==0 and out.is_file())
            ok &= not any(spool.iterdir())
            digest=hashlib.sha256(out.read_bytes()).hexdigest() if out.is_file() else "-"
            print(ch,frames,ext,name,r.returncode,digest,"PASS" if ok else "FAIL",flush=True)
            if not ok or reject: print(r.stderr.decode(errors="replace").strip())
            good &= ok
sys.exit(not good)
