#!/usr/bin/env python3
"""Exact R15 shared PCM inventory; compare configured ELF outputs in three loader modes."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile

FIXTURE_SHA256 = "c000ec32282e250071703333fb9334d4951d8c5bb5e1244ba1b4854f66490292"
MODES = {"host": None, "nofma": "glibc.cpu.hwcaps=-FMA",
         "noavx2fma": "glibc.cpu.hwcaps=-AVX2,-FMA"}

def sha(data):
    return hashlib.sha256(data).hexdigest()

def base_env(libdir):
    env = {k: v for k, v in os.environ.items()
           if not (k.startswith(("SOX_DSD_", "LSX_DSD_", "OMP_", "KMP_", "W2_TRACE_"))
                   or k in ("GLIBC_TUNABLES", "LD_PRELOAD", "LD_LIBRARY_PATH"))}
    env.update(OMP_NUM_THREADS="1", OMP_WAIT_POLICY="PASSIVE", LC_ALL="C", TZ="UTC")
    if libdir:
        env["LD_LIBRARY_PATH"] = str(libdir.resolve())
    return env

def mode_env(base, mode):
    return base | ({"GLIBC_TUNABLES": MODES[mode]} if MODES[mode] else {})

def require(condition, message):
    if not condition:
        raise SystemExit(message)

def verify_modes(exe, env):
    require(exe.read_bytes()[:4] == b"\x7fELF", "use actual configured ELF")
    headers = subprocess.check_output(["readelf", "-l", str(exe)], text=True)
    interp = re.search(r"Requesting program interpreter: ([^\]]+)", headers).group(1)
    for mode, bits in zip(MODES, ((1, 1), (0, 1), (0, 0))):
        diag = subprocess.check_output([interp, "--list-diagnostics"],
                                       env=mode_env(env, mode), text=True)
        def bit(i, j, k):
            return (int(re.search(rf"^x86\.cpu_features\.features\[0x{i}\]\.active\[0x{j}\]=(0x[0-9a-f]+)$",
                                  diag, re.M).group(1), 16) >> k) & 1
        require((bit(0, 2, 12), bit(1, 1, 5)) == bits, f"{mode}: inactive loader contract")

def execute(case, exe, fixture, destination, env):
    destination.mkdir(parents=True)
    output = destination / ("out." + case["suffix"])
    cmd = [str(exe), "-R", "-D", *case["pre"], str(fixture), *case["post"]]
    cmd += ["-n"] if "null-output" in case["extra"] else [str(output)]
    cmd += [str(output) if item == "@OUTPUT@" else item for item in case["effects"]]
    p = subprocess.run(cmd, env=env, capture_output=True, timeout=120)
    stdout = p.stdout.replace(os.fsencode(output), b"OUTPUT")
    stderr = p.stderr.replace(os.fsencode(output), b"OUTPUT")
    audio = stderr if "stderr-output" in case["extra"] else (
        output.read_bytes() if output.exists() else None)
    return p.returncode, audio, stdout, stderr

def receipt(result):
    rc, audio, stdout, stderr = result
    return dict(rc=rc, audio_sha256=None if audio is None else sha(audio),
                stdout_sha256=sha(stdout), stderr_sha256=sha(stderr))

def cases():
    rows = [json.loads(line) for line in Path(__file__).with_name("pcm3-cases.jsonl").read_text().splitlines()]
    require(len(rows) == 22 and all(r["src"] == "stereo-sines.wav" for r in rows), "wrong original case inventory")
    return rows

def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--fixture", type=Path, required=True)
    p.add_argument("--candidate", type=Path, required=True)
    p.add_argument("--candidate-libdir", type=Path)
    p.add_argument("--json", type=Path)
    args = p.parse_args()
    fixture, exe = args.fixture.resolve(), args.candidate.resolve()
    require(sha(fixture.read_bytes()) == FIXTURE_SHA256, "wrong historical PCM fixture")
    env = base_env(args.candidate_libdir)
    verify_modes(exe, env)
    rows = []
    with tempfile.TemporaryDirectory(prefix="sox-pcm3-") as temp:
        for case in cases():
            got = {m: execute(case, exe, fixture, Path(temp)/case["name"]/m, mode_env(env, m)) for m in MODES}
            passed = all(v == got["host"] and v[0] == case["expect"] for v in got.values())
            rows.append(dict(name=case["name"], passed=passed,
                             modes={m: receipt(v) for m, v in got.items()}))
            print(case["name"], "PASS" if passed else "FAIL", flush=True)
    if args.json:
        args.json.write_text(json.dumps(rows, indent=2) + "\n")
    return int(not all(row["passed"] for row in rows))

if __name__ == "__main__":
    raise SystemExit(main())
