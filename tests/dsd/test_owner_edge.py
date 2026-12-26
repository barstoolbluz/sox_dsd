#!/usr/bin/env python3
"""Short owner-fixture edge regression, using the exact supplied DSD bytes."""
import argparse
import math
import pathlib
import struct
import subprocess
import tempfile


def raw64(exe, src, dst, path, precision, rate=48000, buffer=None):
    command = [exe, "-D"]
    if buffer is not None:
        command += ["--buffer", str(buffer)]
    if precision:
        command += ["--precision", "64"]
    if path != "legacy":
        command += ["--decode", path]
    command += [str(src)]
    if path != "legacy":
        command += ["-r", str(rate)]
    command += ["-t", "wav", "-e", "floating-point", "-b", "64", str(dst)]
    if path == "legacy":
        command += ["rate", "-u", str(rate)]
    subprocess.run(command, check=True, timeout=60, capture_output=True)
    wav = dst.read_bytes()
    assert wav[:4] == b"RIFF" and wav[8:12] == b"WAVE"
    assert struct.unpack_from("<I", wav, 4)[0] == len(wav) - 8
    pos = 12
    data, fact = None, None
    while pos + 8 <= len(wav):
        tag, size = struct.unpack_from("<4sI", wav, pos)
        pos += 8
        assert pos + size <= len(wav)
        if tag == b"fact":
            assert size >= 4
            fact = struct.unpack_from("<I", wav, pos)[0]
        if tag == b"data":
            assert size == len(wav) - pos
            data = wav[pos:pos + size]
        pos += size + (size & 1)
    assert pos == len(wav) and data is not None and fact == len(data) // 16
    if len(data) % 16:
        raise AssertionError("unaligned stereo output")
    return tuple(v[0] for v in struct.iter_unpack("<d", data))


def peak(values):
    assert values and all(math.isfinite(v) for v in values)
    mag = max(map(abs, values))
    return 20 * math.log10(mag) if mag else -math.inf


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--sox", required=True, type=lambda x: str(pathlib.Path(x).resolve()))
    p.add_argument("--inputs", required=True, type=pathlib.Path)
    args = p.parse_args()
    # Owner sox_ng 14.8.0.1 measured first/last ms on the exact silence
    # fixtures. See owner return 2026-12-24 results/sox_ng/N-results.txt.
    limits = {64: (-135.1, -122.1), 128: (-141.4, -127.0),
              256: (-180.6, -166.6)}
    errors = []
    with tempfile.TemporaryDirectory() as td:
        dst = pathlib.Path(td) / "decoded.wav"
        for dsd, limit in limits.items():
            for path in ("legacy", "mastering", "wideband"):
                precisions = (False,) if path == "legacy" else (False, True)
                for precision in precisions:
                    pair = []
                    for ext in ("dsf", "dff"):
                        src = args.inputs / f"M-sil-dsd{dsd}.{ext}"
                        try:
                            values = raw64(args.sox, src, dst, path, precision)
                            assert len(values) == 96000, len(values)
                            first = peak(values[:96])
                            last = peak(values[-96:])
                            print(dsd, path, precision, ext, first, last, flush=True)
                            if first > limit[0] or last > limit[1]:
                                errors.append((dsd, path, precision, ext, first, last))
                            pair.append(values)
                        except (subprocess.SubprocessError, AssertionError) as e:
                            errors.append((dsd, path, precision, ext, str(e)))
                    if len(pair) == 2 and pair[0] != pair[1]:
                        errors.append((dsd, path, precision, "container disagreement"))
    if errors:
        raise SystemExit(f"FAIL {len(errors)} cases: {errors}")
    print("PASS 30 exact-fixture decode cases")


if __name__ == "__main__":
    main()
