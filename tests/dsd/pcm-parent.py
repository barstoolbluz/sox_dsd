#!/usr/bin/env python3
"""Compare the original PCM cases against the historical parent and no-FMA interior.

For rate cases only, admit changes within source-derived edge support. Never
change or rebaseline the original receipts. Run with actual configured ELF/DSOs.
"""
import argparse
from fractions import Fraction
import json
import math
import os
from pathlib import Path
import re
import struct
import subprocess

from pcm3 import (FIXTURE_SHA256, MODES, base_env, cases, execute, mode_env,
                  receipt, require, sha, verify_modes)

def wav(data):
    """Return exact non-sample bytes, PCM format and the data chunk."""
    require(data is not None and data[:4] == b"RIFF" and data[8:12] == b"WAVE",
            "missing RIFF/WAVE output")
    require(struct.unpack_from("<I", data, 4)[0] + 8 == len(data), "invalid WAV size")
    i, fmt, payload, outside = 12, None, None, bytearray(data[:12])
    while i < len(data):
        require(i + 8 <= len(data), "truncated WAV chunk")
        tag, size = struct.unpack_from("<4sI", data, i)
        end = i + 8 + size
        require(end + (size & 1) <= len(data), "truncated WAV payload")
        chunk = data[i+8:end]
        if tag == b"fmt ":
            require(fmt is None and size >= 16, "invalid WAV fmt")
            fmt = struct.unpack_from("<HHIIHH", chunk)
            require(fmt[0] in (1, 0xfffe), "not integer PCM")
            if fmt[0] == 0xfffe:
                require(size >= 40 and chunk[24:40] == bytes.fromhex("0100000000001000800000aa00389b71"),
                        "not extensible integer PCM")
        if tag == b"data":
            require(payload is None, "multiple WAV data chunks")
            payload = chunk
            outside.extend(data[i:i+8])
            outside.extend(data[end:end+(size & 1)])
        else:
            outside.extend(data[i:end+(size & 1)])
        i = end + (size & 1)
    require(fmt is not None and payload is not None and len(payload) % fmt[4] == 0,
            "invalid WAV frame geometry")
    return bytes(outside), fmt, payload

def edge_extent(case, exe, fixture, destination, env, in_rate, out_rate):
    """Read actual rate.c stage parameters from its existing -V4 diagnostics.

    The historical rate cases are upsampling; there are no halfband shift
    stages. calc_optimal_lpc_buffer_sizes computes extension_in. DFT taps
    are at L times the stage input clock; polyphase fir_len is per input
    phase. Compose support in original input frames, rounding up. The
    quick cubic has four samples (pre_post=3 for these upsampling ratios).
    Reject unrecognized stage layouts rather than invent a bound.
    """
    require(out_rate > in_rate, "unsupported historical rate stage direction")
    gcd = math.gcd(in_rate, out_rate)
    n = in_rate // gcd
    extension = max((in_rate // 20) // n, 1) * n
    destination.mkdir(parents=True)
    output = destination / "rate-geometry.wav"
    cmd = [str(exe), "-V4", "-R", "-D", *case["pre"], str(fixture),
           *case["post"], str(output), *case["effects"]]
    result = subprocess.run(cmd, env=env, capture_output=True, timeout=120)
    (destination/"rate-geometry.stderr").write_bytes(result.stderr)
    require(result.returncode == 0, "rate geometry run failed")
    output.unlink()
    logs = result.stderr.decode("utf-8", "replace")
    stage_pattern = r"rate: fir_len=(\d+) (?:dft_length=\d+ Fp=\S+ Fs=\S+ Fn=\S+ att=\S+ (\d+)/(\d+)|phases=\d+ coef_interp=\d+ size=\S+)"
    stages = [(int(t), int(l) if l else None, int(m) if m else None)
              for t, l, m in re.findall(stage_pattern, logs)]
    ratio = Fraction(out_rate, in_rate)
    if "-q" in case["effects"]:
        require(not stages, "unexpected quick-rate filter")
        taps = 4
    else:
        require(stages and sum(l is None for _, l, _ in stages) <= 1,
                "unrecognized rate filter diagnostics")
        dft_ratio = math.prod(Fraction(l, m) for _, l, m in stages if l is not None)
        arb_ratio = ratio / dft_ratio
        require(any(l is None for _, l, _ in stages) or arb_ratio == 1,
                "missing arbitrary-rate stage")
        current = Fraction(1)
        support = Fraction(0)
        for count, l, m in stages:
            support += Fraction(count, l or 1) / current
            current *= Fraction(l, m) if l is not None else arb_ratio
        require(current == ratio, "rate stage ratio mismatch")
        taps = math.ceil(support)
    return extension, taps, math.ceil(Fraction(extension+taps) * ratio)

def compare_edges(a, b, extent):
    ha, fa, da = wav(a)
    hb, fb, db = wav(b)
    require(ha == hb and fa == fb and len(da) == len(db) and fa[5] == 32,
            "rate output header/format/length mismatch")
    width = fa[4]
    frames = len(da) // width
    require(2*extent < frames, "edge bound leaves no interior")
    indices = [i for i in range(frames)
               if da[i*width:(i+1)*width] != db[i*width:(i+1)*width]]
    middle = [i for i in indices if extent <= i < frames-extent]
    return not middle, (indices[-1] if indices else None), frames, len(middle)

def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--history", type=Path, required=True)
    p.add_argument("--fixture", type=Path, required=True)
    p.add_argument("--parent", type=Path, required=True)
    p.add_argument("--parent-libdir", type=Path)
    p.add_argument("--candidate", type=Path, required=True)
    p.add_argument("--candidate-libdir", type=Path)
    p.add_argument("--out", type=Path, required=True)
    a = p.parse_args()
    fixture = a.fixture.resolve()
    require(sha(fixture.read_bytes()) == FIXTURE_SHA256, "wrong original PCM fixture")
    _, fixture_fmt, _ = wav(fixture.read_bytes())
    a.out.mkdir()
    envs = {side: base_env(getattr(a, side+"_libdir")) for side in ("parent", "candidate")}
    exes = {side: getattr(a, side).resolve() for side in envs}
    for side in envs:
        verify_modes(exes[side], envs[side])
    rows = []
    root = a.history / "receipts/screen/runs"
    for case in cases():
        name = case["name"]
        dest = a.out.resolve()/name
        historic = {}
        parents = {}
        for mode in ("host", "nofma"):
            h = json.loads((root/name/("parent-"+mode)/"receipt.json").read_text())
            parents[mode] = execute(case, exes["parent"], fixture, dest/("parent-"+mode), mode_env(envs["parent"], mode))
            historic[mode] = all(h[k] == v for k,v in receipt(parents[mode]).items())
        got = {m: execute(case, exes["candidate"], fixture, dest/("candidate-"+m), mode_env(envs["candidate"], m)) for m in MODES}
        parity = all(v == got["host"] and v[0] == case["expect"] for v in got.values())
        ref, actual = parents["nofma"], got["host"]
        extension = taps = extent = middle = 0
        last = frames = None
        if case["effects"][0] == "rate":
            out_rate = int(case["effects"][-1])
            extension, taps, extent = edge_extent(case, exes["candidate"], fixture, dest/"geometry",
                                                  mode_env(envs["candidate"], "nofma"),
                                                  fixture_fmt[2], out_rate)
            interior, last, frames, middle = compare_edges(actual[1], ref[1], extent)
            compatible = interior and actual[0] == ref[0] and actual[2:] == ref[2:]
        else:
            compatible = actual == ref
        passed = all(historic.values()) and parity and compatible
        row = dict(name=name, passed=passed, parent_reproduced=historic, candidate_inter_mode=parity,
                   candidate_parent=compatible, extension_in=extension, filter_taps_in=taps,
                   edge_extent=extent, last_differing_frame=last, frames=frames,
                   interior_differing_frames=middle, parent={m:receipt(v) for m,v in parents.items()},
                   candidate={m:receipt(v) for m,v in got.items()})
        rows.append(row)
        print(f"{name}: {'PASS' if passed else 'FAIL'} E={extent} last={last} "
              f"trailing-edge-start={None if frames is None else frames-extent} interior={middle}", flush=True)
    (a.out/"results.json").write_text(json.dumps(rows, indent=2)+"\n")
    return int(not all(r["passed"] for r in rows))

if __name__ == "__main__":
    raise SystemExit(main())
