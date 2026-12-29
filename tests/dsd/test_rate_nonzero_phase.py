#!/usr/bin/env python3
"""OI-W2-02: non-linear-phase public rate must remain admitted.

Use the original historical PCM fixture (not a replacement) and check
the three original phase cases at multiple buffer sizes. Exact interior
comparison against R15-C is performed by the separate qualification run.
"""
import argparse
import hashlib
import os
from pathlib import Path
import subprocess
import tempfile

FIXTURE_SHA256 = "c000ec32282e250071703333fb9334d4951d8c5bb5e1244ba1b4854f66490292"


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--sox", type=Path, required=True)
    p.add_argument("--fixture", type=Path, required=True)
    a = p.parse_args()
    assert hashlib.sha256(a.fixture.read_bytes()).hexdigest() == FIXTURE_SHA256
    env = {k:v for k,v in os.environ.items()
           if not k.startswith(("SOX_", "LSX_", "OMP_", "P73_", "ZS_"))}
    env.update(LC_ALL="C", TZ="UTC", OMP_NUM_THREADS="1")
    failures, checked = [], 0
    with tempfile.TemporaryDirectory() as tmp:
        for phase in (["-M"], ["-I"], ["-p", "85"]):
            hashes = []
            for size in ("997", "8192", "65536"):
                out = Path(tmp) / "out.raw"
                out.unlink(missing_ok=True)
                cmd = [str(a.sox.resolve()), "-R", "-D", "--buffer", size,
                       str(a.fixture.resolve()), "-t", "raw", "-e", "signed",
                       "-b", "32", str(out), "rate", "-v", *phase, "96000"]
                proc = subprocess.run(cmd, env=env, capture_output=True, timeout=120)
                checked += 1
                if proc.returncode or not out.exists() or out.stat().st_size != 2*2*96000*4:
                    failures.append((phase, size, proc.returncode, proc.stderr.decode(errors="replace")))
                else:
                    hashes.append(hashlib.sha256(out.read_bytes()).hexdigest())
            if len(hashes) == 3 and len(set(hashes)) != 1:
                failures.append((phase, "buffer-dependent", hashes))
    for case in failures:
        print("FAIL", case)
    print(f"{checked} phase runs, {len(failures)} failures")
    return bool(failures)


if __name__ == "__main__":
    raise SystemExit(main())
