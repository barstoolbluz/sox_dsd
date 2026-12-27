#!/usr/bin/env python3
"""Preserve the link and remove only the target actually opened for writing."""
import pathlib
import os
import subprocess
import sys
import wave
import hashlib
binary, root = map(pathlib.Path, sys.argv[1:3])
root.mkdir()
src = root / "input.wav"
with wave.open(str(src), "wb") as f:
    f.setnchannels(1)
    f.setsampwidth(4)
    f.setframerate(48000)
    f.writeframes(bytes(8192 * 4))
ok_all = True
for precision in (32,64):
    for ext in ("dsf","dff"):
        for stage in ("header","body","retarget","normal"):
            path = root / f"{precision}-{stage}.{ext}"
            target = root / f"{precision}-{stage}-{ext}.audio"
            other = root / f"{precision}-{stage}-{ext}.other"
            target.write_bytes(b"previous destination")
            other.write_bytes(b"unrelated file")
            path.symlink_to(target)
            env = os.environ.copy()
            if stage != "normal":
                env["P61_FAIL_STAGE"] = "body" if stage == "retarget" else stage
            if stage == "retarget":
                env.update(P61_RETARGET_PATH=str(path), P61_RETARGET_TO=str(other))
            r = subprocess.run([str(binary),"--precision",str(precision),"--single-threaded",
                                str(src),"-r","dsd64",str(path)],env=env,capture_output=True)
            if stage == "normal":
                ok = r.returncode == 0 and path.is_symlink() and target.is_file()
                digest = hashlib.sha256(target.read_bytes()).hexdigest() if ok else "-"
            else:
                ok = (r.returncode == 2 and path.is_symlink() and not target.exists()
                      and other.read_bytes() == b"unrelated file"
                      and path.readlink() == (other if stage == "retarget" else target))
                digest = "-"
            print(precision,ext,stage,r.returncode,digest,"PASS" if ok else "FAIL",flush=True)
            if not ok:
                print(r.stderr.decode(errors="replace"))
            ok_all &= ok
sys.exit(not ok_all)
