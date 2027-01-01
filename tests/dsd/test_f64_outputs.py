#!/usr/bin/env python3
"""OI-PREC-01: --precision 64 to every PCM output, and through the effects.

Everything here is generated. The binary64 WAV route, which 2.0.3 had, is the
reference for the other writers: an integer file must hold the same rounded
samples and a floating-point file the same words. Exact 32-bit integer input
is the reference for dither and the effects: the binary64 and the standard
precision file must then be equal.
"""
from __future__ import annotations

import argparse
import os
from pathlib import Path
import struct
import subprocess
import tempfile

SOX = None
CLASSES = []


def check(ok, why):
    if not ok:
        raise AssertionError(why)


def case(f):
    CLASSES.append(f)
    return f


def sox(*args, ok=True, threads=None, env=None, where=None):
    more = {**os.environ, 'OMP_NUM_THREADS': str(threads or 1), **(env or {})}
    lead = ['-R'] + (['--multi-threaded'] if threads else [])
    r = subprocess.run([SOX, *lead, *map(str, args)], capture_output=True, env=more, cwd=where)
    check((r.returncode == 0) == ok,
          f'{" ".join(map(str, args))}: rc {r.returncode}: {r.stderr.decode(errors="replace")[-900:]}')
    return r


def f64(*args, **kw):
    return sox('--precision', '64', *args, **kw)


def payload(path):
    """Sample bytes of a WAV, RF64, W64 or CAF file."""
    b = Path(path).read_bytes()
    if b[:4] in (b'RIFF', b'RF64'):
        at = 12
        big = None
        while at + 8 <= len(b):
            tag, n = b[at:at + 4], struct.unpack_from('<I', b, at + 4)[0]
            if tag == b'ds64':
                big = struct.unpack_from('<Q', b, at + 16)[0]
            if tag == b'data':
                return b[at + 8:at + 8 + (big if n == 0xffffffff else n)]
            at += 8 + n + (n & 1)
    elif b[:4] == b'riff':
        at = 40
        while at + 24 <= len(b):
            n = struct.unpack_from('<Q', b, at + 16)[0]
            if b[at:at + 4] == b'data':
                return b[at + 24:at + n]
            at += (n + 7) & ~7
    elif b[:4] == b'caff':
        at = 8
        while at + 12 <= len(b):
            n = struct.unpack_from('>q', b, at + 4)[0]
            if b[at:at + 4] == b'data':
                return b[at + 16:] if n < 0 else b[at + 16:at + 12 + n]
            at += 12 + n
    raise AssertionError(f'{path}: no sample data')


def s32(path):
    return sox(path, '-t', 's32', '-').stdout


def swap(raw, n):
    a = bytearray(raw)
    for i in range(n // 2):
        a[i::n], a[n - 1 - i::n] = a[n - 1 - i::n], a[i::n]
    return bytes(a)


SIGNED = ('-e', 'signed-integer')
PCM = ((*SIGNED, '-b', '16'), (*SIGNED, '-b', '24'), (*SIGNED, '-b', '32'), ('-e', 'unsigned', '-b', '8'),
       ('-e', 'float', '-b', '32'), ('-e', 'float', '-b', '64'))


def inputs(d):
    """One short signal per layout: DSD64, 24-bit, 32-bit and 64-bit float."""
    made = {}
    for name, ch, args in (('i24.wav', 2, ['-b', '24']), ('i32.wav', 2, ['-b', '32']),
                           ('one.wav', 1, ['-b', '24']), ('six.wav', 6, ['-b', '24'])):
        made[name] = d / name
        sox('-D', '-r', '88200', '-c', ch, '-n', *args, made[name], 'synth', '0.2',
            'sine', '997', 'sine', '1511', 'gain', '-3')
    for name, pcm in (('dsd1.dsf', 'one.wav'), ('dsd2.dsf', 'i24.wav'), ('dsd6.dff', 'six.wav')):
        made[name] = d / name
        layout = ['--dsd-layout', 'FL,FR,FC,LFE,BL,BR'] if 'six' in pcm else []
        sox(*layout, made[pcm], '-r', '2822400', made[name])
    f64(made['dsd2.dsf'], '-r', '88200', '-e', 'float', '-b', '64', d / 'f64.wav')
    made['f64.wav'] = d / 'f64.wav'
    return made


@case
def w64(d, src):
    """Every sample format of the W64 writer."""
    n = 0
    for name in ('dsd2.dsf', 'dsd1.dsf', 'dsd6.dff', 'i24.wav', 'i32.wav', 'f64.wav'):
        rate = ['-r', '88200'] if name.startswith('dsd') else []
        for fmt in PCM:
            f64('-D', src[name], *rate, *fmt, d / 'o.w64')
            f64('-D', src[name], *rate, *fmt, d / 'o.wav')
            check(payload(d / 'o.w64') == payload(d / 'o.wav'), f'{name} {fmt}: W64 samples differ')
            n += 1
        # Binary64 keeps the speaker mask of a PCM source, as it does in WAV.
        for fmt in PCM[:4] if rate else ():
            sox('-D', src[name], *rate, *fmt, d / 's.w64')
            f64('-D', src[name], *rate, *fmt, d / 'o.w64')
            head = len((d / 's.w64').read_bytes()) - len(payload(d / 's.w64'))
            check((d / 's.w64').read_bytes()[:head] == (d / 'o.w64').read_bytes()[:head],
                  f'{name} {fmt}: W64 header differs from standard precision')
            n += 1
    for enc in ('a-law', 'u-law', 'ima-adpcm', 'ms-adpcm'):
        name = src['i32.wav']
        sox('-D', name, '-e', enc, d / 's.w64')
        f64('-D', name, '-e', enc, d / 'o.w64')
        check(len(payload(d / 's.w64')) == len(payload(d / 'o.w64')) > 0, f'W64 {enc}')
        n += 1
    return n


def sparse_wav(path, bits, tag, frames):
    """Stereo 88.2 kHz silence with one marked frame at the end, as RF64."""
    align = bits // 4
    data = frames * align
    with open(path, 'wb') as f:
        f.write(b'RF64\xff\xff\xff\xffWAVEds64' + struct.pack('<IQQQI', 28, data + 72, data, frames, 0) +
                b'fmt ' + struct.pack('<IHHIIHH', 16, tag, 2, 88200, 88200 * align, align, bits) +
                b'data\xff\xff\xff\xff')
        f.truncate(f.tell() + data - align)
        f.seek(0, 2)
        f.write(struct.pack('<ii', 1 << 20, -1 << 20) if tag == 1 else struct.pack('<dd', .25, -.25))


@case
def wav_4gb(d, src):
    """RIFF up to 4 GiB, RF64 above, on both sides of the limit."""
    limit = (1 << 32) // 16
    for frames, magic in ((limit - 16, b'RIFF'), (limit + 16, b'RF64')):
        # 32-bit samples in, 64-bit samples out: the input stays below the limit.
        sparse_wav(d / 'in.wav', 32, 1, frames)
        f64(d / 'in.wav', '-e', 'float', '-b', '64', d / 'out.wav')
        size = (d / 'out.wav').stat().st_size
        with open(d / 'out.wav', 'rb') as f:
            head = f.read(200)
            f.seek(-16, 2)
            last = struct.unpack('<dd', f.read(16))
        check(head[:4] == magic, f'{frames} frames: {head[:4]}')
        at = head.index(b'data')
        n = struct.unpack_from('<I', head, at + 4)[0]
        if magic == b'RF64':
            riff, data, count = struct.unpack_from('<QQQ', head, head.index(b'ds64') + 8)
            check(n == struct.unpack_from('<I', head, 4)[0] == 0xffffffff and riff == size - 8 and
                  data == frames * 16 and count == frames, 'RF64 sizes')
        else:
            check(n == frames * 16 and struct.unpack_from('<I', head, 4)[0] == size - 8, 'RIFF sizes')
        check(size == at + 8 + frames * 16 and last == (2.0**-11, -2.0**-11), 'RF64 extent or last frame')
        # A 24-bit copy of the large file reads it back through the same limit.
        f64(d / 'out.wav', '-e', 'signed-integer', '-b', '24', d / 'back.w64')
        with open(d / 'back.w64', 'rb') as f:
            f.seek(-6, 2)
            check(f.read(6) == b'\0\x10\0\0\xf0\xff', 'read back')
    return 2


@case
def other_writers(d, src):
    """FLAC, WavPack and the other PCM files."""
    n = 0
    kinds = [('flac', ('-b', '16'), 2), ('flac', ('-b', '24'), 3), ('wv', ('-b', '8'), 1),
             ('wv', ('-b', '16'), 2), ('wv', ('-b', '24'), 3), ('wv', ('-b', '32'), 4),
             ('aiff', (*SIGNED, '-b', '24'), 3), ('aifc', (*SIGNED, '-b', '32'), 4), ('au', (*SIGNED, '-b', '24'), 3),
             ('caf', (*SIGNED, '-b', '24'), 3), ('sf', (*SIGNED, '-b', '16'), 2), ('s24', (), 3)]
    for name in ('dsd2.dsf', 'dsd1.dsf', 'i32.wav', 'f64.wav'):
        rate = ['-r', '88200'] if name.startswith('dsd') else []
        for ext, fmt, size in kinds:
            bits = ('-e', 'signed-integer', '-b', str(8 * size)) if size > 1 else ('-e', 'unsigned', '-b', '8')
            f64('-D', src[name], *rate, *fmt, d / f'o.{ext}')
            f64('-D', src[name], *rate, *bits, d / 'o.wav')
            raw = ['-r', '88200', '-c', '1' if name == 'dsd1.dsf' else '2'] if ext == 's24' else []
            a = sox(*raw, d / f'o.{ext}', '-t', 's32', '-').stdout
            check(a == s32(d / 'o.wav') and a, f'{name} to {ext} {fmt}: samples differ')
            n += 1
        for ext, size in (('au', 8), ('aifc', 8), ('caf', 8), ('sf', 8), ('f64', 8), ('f32', 4), ('au', 4)):
            fmt = () if ext in ('f64', 'f32') else ('-e', 'float', '-b', str(8 * size))
            f64(src[name], *rate, *fmt, d / f'o.{ext}')
            f64(src[name], *rate, '-e', 'float', '-b', str(8 * size), d / 'o.wav')
            want = payload(d / 'o.wav')
            got = (d / f'o.{ext}').read_bytes()
            check(want in got or swap(want, size) in got, f'{name} to {ext} float{8 * size}: words differ')
            n += 1
    for ext in ('ogg', 'mp3', 'opus'):
        r = f64(src['i24.wav'], d / f'refused.{ext}', ok=False)
        check(not (d / f'refused.{ext}').exists() and b'no output created' in r.stderr,
              f'{ext}: {r.stderr!r}')
        n += 1
    return n


def main():
    global SOX
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--sox', required=True)
    ap.add_argument('--only', action='append')
    a = ap.parse_args()
    SOX = str(Path(a.sox).resolve())
    failed = 0
    with tempfile.TemporaryDirectory() as t:
        src = inputs(Path(t))
        for f in CLASSES:
            if a.only and f.__name__ not in a.only:
                continue
            with tempfile.TemporaryDirectory(dir=t) as w:
                try:
                    print(f'PASS {f.__name__}: {f(Path(w), src)} checks', flush=True)
                except AssertionError as e:
                    failed += 1
                    print(f'FAIL {f.__name__}: {e}', flush=True)
    return failed != 0


if __name__ == '__main__':
    raise SystemExit(main())
