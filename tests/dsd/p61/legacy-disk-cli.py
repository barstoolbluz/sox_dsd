#!/usr/bin/env python3
"""Legacy direct WAV-to-DSD disk admission, using real files and simulated blocks."""
import hashlib
import os
import pathlib
import struct
import subprocess
import sys
import wave

binary, root, other = map(pathlib.Path, sys.argv[1:4])
root.mkdir()
other.mkdir()
spool = root / "spool"
spool.mkdir()
assert spool.stat().st_dev != other.stat().st_dev
ok_all = True
for channels, frames in ((1, 7), (2, 513), (2, 1100)):
    source = root / f"input-{channels}-{frames}.wav"
    with wave.open(str(source), "wb") as f:
        f.setnchannels(channels)
        f.setsampwidth(4)
        f.setframerate(48000)
        f.writeframes(b"".join(struct.pack("<i", (i % 17 - 8) * 10000)
                               for i in range(channels * frames)))
    native = (frames * 2822400 + 24000) // 48000
    scan = channels * ((frames * 4 + 4095) // 4096)
    for ext in ("dsf", "dff"):
        data = ((native + 32767) // 32768) * 4096 * channels if ext == "dsf" else ((native + 7) // 8) * channels
        size = data + 92 if ext == "dsf" else data + (data & 1) + 136 + 4 * channels
        output = (size + 4095) // 4096
        cases = [
            ("direct-short", root, False, 0, output - 1, True, True),
            ("same-short", root, True, scan + output - 1, scan + output - 1, True, True),
            ("separate-spool-short", other, True, scan - 1, output, True, False),
            ("separate-output-short", other, True, scan, output - 1, True, False),
            ("direct-exact", root, False, 0, output, False, False),
            ("same-exact", root, True, scan + output, scan + output, False, False),
            ("separate-exact", other, True, scan, output, False, False),
        ]
        for name, directory, auto, sb, ob, reject, existing in cases:
            dest = directory / f"{channels}-{frames}-{name}.{ext}"
            marker = b"existing destination"
            if existing:
                dest.write_bytes(marker)
            env = dict(os.environ, P60_SPOOL_BLOCKS=str(sb), P60_OUTPUT_BLOCKS=str(ob))
            args = [str(binary), "--precision", "legacy", "--single-threaded", "--temp", str(spool)]
            if auto:
                args.append("--auto-headroom")
            r = subprocess.run(args + [str(source), "-r", "dsd64", str(dest)], env=env, capture_output=True)
            untouched = dest.is_file() and dest.read_bytes() == marker if existing else not dest.exists()
            ok = (r.returncode == 2 and untouched and b"disk admission" in r.stderr) if reject else (r.returncode == 0 and dest.is_file())
            ok = ok and not any(spool.iterdir())
            digest = hashlib.sha256(dest.read_bytes()).hexdigest() if dest.is_file() and not reject else "-"
            print(channels, frames, ext, name, r.returncode, digest, "PASS" if ok else "FAIL", flush=True)
            if not ok:
                print(r.stderr.decode(errors="replace"))
            ok_all &= ok
sys.exit(not ok_all)
