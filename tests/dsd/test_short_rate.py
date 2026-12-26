#!/usr/bin/env python3
"""Short public rate, including exact ordinary WAV data/fact/RIFF extents."""
import argparse
import pathlib
import struct
import subprocess
import tempfile
import wave


def inspect_wav(path, channels, frames):
    data = path.read_bytes()
    assert data[:4] == b"RIFF" and data[8:12] == b"WAVE"
    assert struct.unpack_from("<I", data, 4)[0] == len(data) - 8
    pos, fact, audio = 12, None, None
    while pos + 8 <= len(data):
        tag, size = struct.unpack_from("<4sI", data, pos)
        pos += 8
        if tag == b"data":
            # Check physical bytes independently of the header.
            assert len(data) - pos == frames * channels * 8, (
                "physical frames", (len(data) - pos) // (channels * 8), frames)
            assert size == len(data) - pos, ("declared data", size, len(data) - pos)
            audio = data[pos:pos + size]
        assert size <= len(data) - pos, ("chunk extent", tag, size)
        if tag == b"fact":
            assert size >= 4
            fact = struct.unpack_from("<I", data, pos)[0]
        pos += size + (size & 1)
    assert pos == len(data)
    assert audio is not None and fact == frames, ("fact", fact, frames)
    return audio


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--sox", required=True, type=lambda x: str(pathlib.Path(x).resolve()))
    p.add_argument("--extended", action="store_true")
    a = p.parse_args()
    lengths = (1, 2, 3, 4, 5, 8, 10, 20, 50, 100, 441, 4410)
    rates = (48000, 96000, 192000, 384000, 22050, 8000, 44100)
    errors, cases = [], 0
    with tempfile.TemporaryDirectory() as td:
        t = pathlib.Path(td)
        for ch in (1, 2):
            for n in lengths:
                with wave.open(str(t / "in.wav"), "wb") as f:
                    f.setparams((ch, 2, 44100, n, "NONE", "not compressed"))
                    f.writeframes(struct.pack("<" + "h" * (n * ch),
                                              *(i * 97 % 2000 - 1000 for i in range(n * ch))))
                for r in rates:
                    for q in (("-q", "-h", "-u") if a.extended else ("-u",)):
                        reference = None
                        for buf in ((512, 1024, 8192) if a.extended else (8192,)):
                            cases += 1
                            nominal = (2 * n * r + 44100) // 88200
                            cmd = [a.sox, "-D", "--buffer", str(buf), str(t / "in.wav"),
                                   "-t", "wav", "-e", "floating-point", "-b", "64",
                                   str(t / "out.wav"), "rate", q, str(r)]
                            try:
                                subprocess.run(cmd, check=True, timeout=10, capture_output=True)
                                audio = inspect_wav(t / "out.wav", ch, nominal)
                                if reference is not None:
                                    assert audio == reference, "buffer-dependent output"
                                reference = audio
                            except (AssertionError, subprocess.SubprocessError) as e:
                                errors.append((ch, n, r, q, buf, str(e)))
    for row in errors:
        print("FAIL", *row)
    print(f"cases={cases} failures={len(errors)}")
    return bool(errors)


if __name__ == "__main__":
    raise SystemExit(main())
