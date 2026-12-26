#!/usr/bin/env python3
"""Synthetic edge, stereo independence, short-stream and high-rate routes.

Optional exact sox_ng 14.8.0.1 comparator executes only on owner-supplied
binary. No music, elapsed-time measurements or external data.
"""
import argparse
import pathlib
import struct
import subprocess
import tempfile

from test_owner_edge import peak, raw64

ROUTES = (("legacy", False), ("mastering", False), ("wideband", False),
          ("mastering", True), ("wideband", True))
REV = bytes(int(f"{i:08b}"[::-1], 2) for i in range(256))


def write_dsf(path, hz, channels):
    n = len(channels[0])
    assert len(channels) == 2 and len(channels[1]) == n
    block = 4096
    per = (n + block - 1) // block * block
    pad = [c + bytes(per - n) for c in channels]
    data = b"".join(pad[c][g:g + block] for g in range(0, per, block) for c in range(2))
    fmt = b"fmt " + struct.pack("<QIIIIIIQII", 52, 1, 0, 2, 2, hz, 1, n * 8, block, 0)
    body = fmt + b"data" + struct.pack("<Q", 12 + len(data)) + data
    path.write_bytes(b"DSD " + struct.pack("<QQQ", 28, 28 + len(body), 0) + body)


def write_dff(path, hz, channels):
    def ck(tag, body):
        return tag + struct.pack(">Q", len(body)) + body + bytes(len(body) & 1)
    assert len(channels) == 2 and len(channels[0]) == len(channels[1])
    prop = b"SND " + ck(b"FS  ", struct.pack(">I", hz)) + ck(b"CHNL", struct.pack(">H", 2) + b"SLFTSRGT")
    name = b"not compressed"
    prop += ck(b"CMPR", b"DSD " + bytes([len(name)]) + name)
    a, b = channels
    data = bytearray(2 * len(a))
    data[0::2], data[1::2] = a, b
    body = b"DSD " + ck(b"FVER", struct.pack(">I", 0x01050000)) + ck(b"PROP", prop) + ck(b"DSD ", bytes(data).translate(REV))
    path.write_bytes(b"FRM8" + struct.pack(">Q", len(body)) + body)


def read_bits(path, hz):
    d = path.read_bytes()
    if path.suffix == ".dsf":
        assert d[:4] == b"DSD " and d[28:32] == b"fmt "
        _, _, _, ch, rate, order, frames, block, _ = struct.unpack_from("<IIIIIIQII", d, 40)
        assert ch == 2 and rate == hz and order == 1 and frames % 8 == 0
        assert d[80:84] == b"data"
        size = struct.unpack_from("<Q", d, 84)[0]
        data = d[92:80 + size]
        per = [bytearray(), bytearray()]
        for g in range(0, len(data), block * 2):
            for c in range(2):
                per[c] += data[g + c * block:g + (c + 1) * block]
        return tuple(bytes(p[:frames // 8]) for p in per)
    assert d[:4] == b"FRM8" and d[12:16] == b"DSD "
    pos = 16
    rate = None
    while pos + 12 <= len(d):
        tag, size = struct.unpack_from(">4sQ", d, pos)
        pos += 12
        assert pos + size <= len(d)
        if tag == b"PROP":
            assert d[pos:pos+4] == b"SND "
            sub = pos + 4
            while sub + 12 <= pos + size:
                st, sn = struct.unpack_from(">4sQ", d, sub)
                sub += 12
                assert sub + sn <= pos + size
                if st == b"FS  ":
                    assert sn == 4
                    rate = struct.unpack_from(">I", d, sub)[0]
                sub += sn + (sn & 1)
        if tag == b"DSD ":
            assert rate == hz
            data = d[pos:pos + size].translate(REV)
            assert size % 2 == 0
            return data[0::2], data[1::2]
        pos += size + (size & 1)
    raise AssertionError("missing DFF data")


def run(exe, *args):
    subprocess.run([exe, *map(str, args)], check=True, capture_output=True, timeout=120)


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--sox", required=True)
    p.add_argument("--encoder", help="exact P40G binary for reference fixture generation")
    p.add_argument("--comparator", help="exact sox_ng 14.8.0.1 binary")
    p.add_argument("--inputs", required=True, type=pathlib.Path)
    a = p.parse_args()
    exe = str(pathlib.Path(a.sox).resolve())
    enc = str(pathlib.Path(a.encoder or a.sox).resolve())
    comp = str(pathlib.Path(a.comparator).resolve()) if a.comparator else None
    with tempfile.TemporaryDirectory() as td:
        t = pathlib.Path(td)
        out = t / "out.wav"
        def decode(src, route, frames, buffer=None):
            x = raw64(exe, src, out, *route, buffer=buffer)
            assert len(x) == frames * 2, (src.name, route, len(x), frames)
            return x
        def pair(name, hz, channels):
            dsf, dff = t / (name + ".dsf"), t / (name + ".dff")
            write_dsf(dsf, hz, channels)
            write_dff(dff, hz, channels)
            return dsf, dff
        hz = 2822400
        sil = read_bits(a.inputs / "M-sil-dsd64.dsf", hz)
        low = read_bits(a.inputs / "M-lowsine-dsd64.dsf", hz)
        n = hz // 8 // 4
        left, right = low[0][:n], sil[0][n:2*n]
        mixed = bytes([0x69]) * (hz // 80) + left[:n - hz // 80]
        for label, l, r in (("nonidentical", left, right), ("idle-mixed", mixed, right),
                            ("idle-neighbor", bytes([0x69]) * n, right)):
            inputs = pair(label, hz, (l, r))
            aa, bb = pair(label+"-aa", hz, (l, l))[0], pair(label+"-bb", hz, (r, r))[0]
            for route in ROUTES:
                x = decode(inputs[0], route, 12000)
                assert x == decode(inputs[1], route, 12000)
                assert x[0::2] == decode(aa, route, 12000)[0::2]
                assert x[1::2] == decode(bb, route, 12000)[1::2]
                print("PASS", label, route, flush=True)
        for nb in (1, 8, 9, 100, 101, 1000):
            inputs = pair("short", hz, (sil[0][:nb], sil[1][:nb]))
            frames = (2 * nb * 8 * 48000 + hz) // (2 * hz)
            for route in ROUTES:
                assert decode(inputs[0], route, frames) == decode(inputs[1], route, frames)
            print("PASS short", nb, frames, flush=True)
        fade = t / "fade.wav"
        run(enc, "-D", "-n", "-r", 44100, "-c", 2, "-b", 24, fade,
            "synth", "1.5", "sine", 997, "vol", "0.1", "fade", 0, "1.5", "0.5", "pad", 0, "0.25")
        fdsf = t / "fade.dsf"
        run(enc, "-D", fade, "-r", hz, fdsf)
        for route in ROUTES:
            x = decode(fdsf, route, 84000)
            assert peak(x[-96:]) <= -125, (route, peak(x[-96:]))
            assert -27 <= peak(x[960:96000]) <= -25
            assert x == decode(fdsf, route, 84000, 512)
            print("PASS fade", route, peak(x[-96:]), flush=True)
        sw = t / "silence.wav"
        run(enc, "-D", "-n", "-r", 44100, "-c", 2, "-b", 24, sw, "trim", 0, "0.25")
        for native in (22579200,45158400):
            src = t / "high.dsf"
            run(enc,"-D",sw,"-r",native,src)
            channels = read_bits(src,native)
            assert len(channels[0])*8 == native//4
            hi = pair("high-copy",native,channels)
            ref = raw64(comp,hi[0],out,"legacy",False) if comp else None
            for route in ROUTES:
                x = decode(hi[0],route,12000)
                assert x == decode(hi[1],route,12000)
                first,last = peak(x[:96]),peak(x[-96:])
                # Guard measured high-rate owner V8 floor generously for
                # compiler/precision variation; actual comparator is separate.
                assert first <= -180 and last <= -180, (native,route,first,last)
                if ref is not None:
                    assert first <= peak(ref[:96]) and last <= peak(ref[-96:]), (native,route,first,last)
                print("PASS high edge",native,route,first,last,flush=True)
        small = t / "small.wav"
        run(exe,"-D","-n","-r",44100,"-c",2,"-b",24,small,"trim",0,"0.025")
        # Use exact count from actual source WAV instead of assuming trim rounds
        # fractional source frames the same as the native integer clock.
        import wave
        with wave.open(str(small),"rb") as wf:
            source_frames = wf.getnframes()
        rates=(11289600,22579200,45158400)
        paths={}
        for native in rates:
            for ext in ("dsf","dff"):
                src=t/f"enc-{native}.{ext}"
                run(exe,"-D","--precision",64,small,"-r",native,src)
                channels=read_bits(src,native)
                assert len(channels[0])*8 == source_frames*native//44100
                paths[native,ext]=src
            assert read_bits(paths[native,"dsf"],native)==read_bits(paths[native,"dff"],native)
            print("PASS binary64 encode",native,flush=True)
        for source in rates:
            for dest in rates:
                if dest == source: continue
                outputs=[]
                for ext in ("dsf","dff"):
                    target=t/f"tr-{dest}.{ext}"
                    run(exe,"-D","--precision",64,paths[source,ext],"-r",dest,target)
                    bits=read_bits(target,dest)
                    assert len(bits[0])*8 == source_frames*dest//44100
                    outputs.append(bits)
                assert outputs[0]==outputs[1]
                print("PASS binary64 transcode",source,dest,flush=True)
        print("PASS extended synthetic edge and route checks; comparator", "executed" if comp else "not supplied")


if __name__ == "__main__":
    main()
