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
import shutil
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
    check(ok is None or (r.returncode == 0) == ok,
          f'{" ".join(map(str, args))}: rc {r.returncode}: {r.stderr.decode(errors="replace")[-900:]}')
    return r


def f64(*args, **kw):
    return sox('--precision', '64', *args, **kw)


def info(*args):
    return subprocess.run([SOX, '--i', *map(str, args)], capture_output=True, check=True).stdout.strip()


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


@case
def wide_codecs(d, src):
    """32-bit integer FLAC and 32-bit float WavPack, at both precisions: the
    samples of the WAV file of that format, and the codec's own decoder agrees."""
    n = 0
    flac32, float32 = ('-b', '32'), ('-e', 'floating-point', '-b', '32')
    old_flac = sox('-n', *flac32, d / 'probe.flac', 'trim', '0', '0.01', ok=None)
    have32 = old_flac.returncode == 0
    if not have32:
        check(b'libFLAC 1.4.0' in old_flac.stderr and not (d / 'probe.flac').exists(), old_flac.stderr)
        for source in (src['i32.wav'], src['dsd2.dsf']):
            for p in ('32', '64'):
                keep = d / 'keep.flac'
                keep.write_bytes(b'old')
                r = sox('--precision', p, source, *flac32, *(['-r', '88200'] if source.suffix == '.dsf' else []),
                        keep, ok=False)
                check(b'libFLAC 1.4.0' in r.stderr and keep.read_bytes() == b'old', r.stderr)
                n += 1
        print('NOT RUN: 32-bit FLAC output (libFLAC before 1.4.0)')
    for name in ('dsd2.dsf', 'dsd1.dsf', 'i24.wav', 'i32.wav', 'f64.wav'):
        rate = ['-r', '88200'] if name.startswith('dsd') else []
        for p in ('32', '64'):
            for ext, fmt, wav_fmt, tool in (
                    ('flac', flac32, ('-e', 'signed-integer', '-b', '32'),
                     ['flac', '-d', '-s', '-f', '--force-raw-format', '--endian=little', '--sign=signed', '-o']),
                    ('wv', float32, float32, ['wvunpack', '-q', '-y', '-r', '-o'])):
                if ext == 'flac' and not have32:
                    continue
                out, wav = d / f'o.{ext}', d / 'o.wav'
                r = sox('--precision', p, src[name], *rate, *fmt, out)
                check(b"can't encode" not in r.stderr, f'{name} {ext}: {r.stderr!r}')
                sox('--precision', p, src[name], *rate, *wav_fmt, wav)
                check(info('-b', out) == b'32', f'{name} {ext} {p}: not 32-bit')
                check(s32(out) == s32(wav) and s32(wav), f'{name} {ext} {p}: samples differ')
                if shutil.which(tool[0]):
                    command = [*tool, d / 'o.raw', out]
                    subprocess.run([str(x) for x in command], check=True, capture_output=True)
                    check((d / 'o.raw').read_bytes() == payload(wav), f'{name} {ext} {p}: {tool[0]} disagrees')
                n += 1
    # Only a request for 32 bits gives a 32-bit FLAC file.
    sox(src['i32.wav'], d / 'o.flac')
    check(info('-b', d / 'o.flac') == b'24', 'FLAC default is not 24 bits')
    # A float request at another size still takes the integer fallback.
    sox(src['i24.wav'], '-e', 'floating-point', '-b', '24', d / 'o.wv')
    check(info('-e', d / 'o.wv') == b'WavPack', 'float 24-bit WavPack')
    # Clips are counted as for WAV.
    for p in ('32', '64'):
        for ext, fmt in (('flac', flac32), ('wv', float32)):
            if ext == 'flac' and not have32:
                continue
            r = sox('--precision', p, src['i24.wav'], *fmt, d / f'o.{ext}', 'vol', '8')
            check(b'clip' in r.stderr or (p, ext) == ('64', 'wv'), f'{ext} {p}: no clip report')
            n += 1
    return n + 2


def same_as_standard(d, source, out, effects, what, lsb=0):
    """Exact 32-bit input: the binary64 file equals the standard one."""
    name = d / out[-1]
    sox(source, *out[:-1], name, *effects)
    want = s32(name) if name.suffix != '.wav' else payload(name)
    f64(source, *out[:-1], name, *effects)
    got = s32(name) if name.suffix != '.wav' else payload(name)
    check(len(want) == len(got) and want, f'{what}: {len(want)} and {len(got)} bytes')
    if want == got:
        return 0
    got = s32(name)
    sox(source, *out[:-1], name, *effects)
    want = s32(name)
    a, b = (struct.unpack(f'<{len(x) // 4}i', x) for x in (want, got))
    worst = max(abs(x - y) for x, y in zip(a, b))
    check(worst <= lsb, f'{what}: differs by up to {worst}')
    return worst


def chain(*args):
    lines = sox('-V3', *args).stderr.decode().splitlines()
    return [x.split('effects chain: ')[1].split() for x in lines if 'effects chain: ' in x]


DITHERS = [[], ['-S'], ['-s'], ['-a'], ['-s', '-a'], ['-S', '-a'], ['-p', '12'], ['-p', '20', '-s']] + \
    [['-f', f] for f in ('lipshitz', 'f-weighted', 'modified-e-weighted', 'improved-e-weighted',
                         'gesemann', 'shibata', 'low-shibata', 'high-shibata')] + \
    [['-f', f'shibata-A{i}'] for i in (*range(7), '-saturated')] + \
    [['-f', f'shibata-B{i}'] for i in range(7)]


@case
def dither(d, src):
    """Automatic and explicit dither: the bytes of the standard path."""
    n = 0
    for rate in ('44100', '48000', '96000', '11025'):
        x = d / f'{rate}.wav'
        # Loud enough to clip, then exact zeros and 16-bit samples for -a.
        sox('-r', rate, '-c', '2', '-n', '-b', '32', d / 'a.wav', 'synth', '0.3', 'sine', '997',
            'sine', '301', 'gain', '-0.0001')
        sox('-D', '-r', rate, '-c', '2', '-n', '-b', '16', d / 'b.wav', 'synth', '0.1', 'sine', '441',
            'gain', '-9', 'pad', '0', '0.05')
        sox(d / 'a.wav', d / 'b.wav', d / 'a.wav', '-b', '32', x)
        for bits in ('16', '8', '20') if rate == '44100' else ('16',):
            kind = ['-b', bits, 'o.flac'] if bits == '20' else ['-b', bits, 'o.wav']
            if bits == '20':
                kind = ['-b', '24', 'o.wav']
            if bits != '20':
                same_as_standard(d, x, kind, [], f'{rate} automatic {bits}')
            for o in DITHERS:
                if (bits == '8' and '-p' in o) or (rate == '11025' and o[-1:] in (['shibata-A0'], ['shibata-A1'])):
                    continue  # the latter stop SoX at every precision (OI-EFF-01)
                same_as_standard(d, x, kind, ['dither', *o], f'{rate} dither {o} to {bits} bits')
                n += 1
    # Where SoX puts it: behind the rate effect that -r adds, and its warning.
    x = d / '96000.wav'
    for args in (['-r', '48000'], ['-c', '1'], ['-r', '44100', '-c', '1']):
        for effects in (['dither', '-s'], [], ['vol', '0.5'], ['dither', 'pad', '1s'],
                        ['highpass', '20', 'dither', '-S', 'vol', '0.9']):
            check(chain(x, *args, '-b', '16', d / 'o.wav', *effects) ==
                  chain('--precision', '64', x, *args, '-b', '16', d / 'o.wav', *effects),
                  f'{args} {effects}: another order of effects')
            n += 1
    r = f64(x, '-b', '16', d / 'o.wav', 'dither', 'vol', '0.5')
    check(b'should not follow dither' in r.stderr, 'no warning for an effect behind dither')
    # -D turns it off; the other outputs take it as WAV does.
    f64('-D', x, '-b', '16', d / 'o.wav')
    f64(x, '-b', '16', d / 'p.wav')
    check(payload(d / 'o.wav') != payload(d / 'p.wav'), '-D did not turn dither off')
    for ext in ('w64', 'flac', 'wv', 'aiff'):
        f64(x, '-b', '16', d / f'o.{ext}')
        check(s32(d / f'o.{ext}') == s32(d / 'p.wav'), f'dither to {ext}')
        n += 1
    # A DSD decode: dithered once, the same bytes for every thread count.
    f64(src['dsd2.dsf'], '-r', '44100', '-b', '16', d / 'o.wav')
    for t in (1, 2, 5):
        f64(src['dsd2.dsf'], '-r', '44100', '-b', '16', d / 'p.wav', threads=t)
        check((d / 'o.wav').read_bytes() == (d / 'p.wav').read_bytes(), f'{t} threads')
        n += 1
    r = f64(x, '-r', '2822400', d / 'refused.wav', 'dither', '-p', '1', ok=False)
    check(not (d / 'refused.wav').exists(), 'dither -p 1')
    return n


EXACT = ['trim 0.05', 'trim 0.05 0.1', 'trim 0.01 0.02 =0.05 =0.06', 'trim 0 -0.05', 'pad 0.1', 'pad 0 0.1',
         'pad 10s@0.05 7s', 'pad %0.3', 'gain -3.7', 'gain 6', 'gain 0.01', 'remix 2 1', 'remix 1,2', 'remix 1v0.3,2v-0.7 2 1,2i',
         'remix -m 1,2 0', 'remix -p 1,2', 'remix -', 'channels 1', 'channels 4', 'channels 2',
         'rate 48000', 'rate -q 22050', 'rate -l 44100', 'rate -m 48000', 'rate -h 192000',
         'rate -v 44100', 'rate -v -I 96000', 'rate -v -M -b 90 32000', 'rate -v 88201',
         'highpass 30', 'highpass -1 100', 'lowpass 3000', 'lowpass -1 500', 'equalizer 1000 1q 6',
         'bass 9', 'bass -9 200', 'treble 12', 'treble -6 5000', 'bandpass 1000 2o', 'bandpass -c 900 1q',
         'bandreject 1000 1q', 'allpass 700 0.7q', 'allpass -1 700', 'band 1000', 'band -n 1000 300',
         'riaa', 'biquad 0.5 -0.2 0.1 1 -0.9 0.3']
# SoX drops the fraction of these products; binary64 keeps it and rounds once.
TRUNCATED = ['vol 0.7', 'vol -3 dB', 'vol 3', 'vol -0.5', 'vol 2.5 amplitude 0.02', 'fade 0.05',
             'fade t 0.02 0 0.05', 'fade q 0.02 0.15 0.05', 'fade h 0.01 0.1', 'fade l 0.05', 'fade p 0.05 0 0.05']


@case
def effects(d, src):
    """One effect on exact 32-bit samples, 32-bit output: SoX's bytes."""
    n = 0
    loud = d / 'loud.wav'
    sox('-D', src['i32.wav'], '-b', '32', loud, 'gain', '2.9')
    for x in (src['i32.wav'], loud):
        for e in EXACT:
            same_as_standard(d, x, ['o.wav'], e.split(), e)
            n += 1
        for e in TRUNCATED:
            same_as_standard(d, x, ['o.wav'], e.split(), e, lsb=1)
            n += 1
    sox('-D', src['i32.wav'], '-r', '44100', '-b', '32', d / 'cd.wav')
    same_as_standard(d, d / 'cd.wav', ['o.wav'], ['deemph'], 'deemph')
    # The effects that -r and -c add.
    for args in (['-r', '48000'], ['-c', '1'], ['-c', '4']):
        same_as_standard(d, src['i32.wav'], [*args, '-b', '32', 'o.wav'], [], str(args))
        n += 1
    # No clipping between steps, one report at the output.
    f64(loud, '-e', 'float', '-b', '64', d / 'a.wav', 'gain', '20', 'gain', '-20')
    f64(loud, '-e', 'float', '-b', '64', d / 'b.wav', 'gain', '20', 'pad', '0', 'gain', '-20')
    a, b = (struct.unpack(f'<{len(x) // 8}d', x) for x in (payload(d / 'a.wav'), payload(d / 'b.wav')))
    check(max(abs(x - y) for x, y in zip(a, b)) < 2.0**-50, 'a step clipped')
    r = f64(loud, '-b', '32', d / 'a.wav', 'bass', '10')
    check(r.stderr.count(b'output clipped') == 1 and b'bass clipped' not in r.stderr, f'{r.stderr!r}')
    for refused in ('norm', 'gain -n', 'gain -l 3', 'compand 0.1,0.2 6:-70,-60,-20', 'reverb', 'echo 0.8 0.9 100 0.3'):
        r = f64(loud, d / 'refused.wav', *refused.split(), ok=False)
        check(not (d / 'refused.wav').exists() and b'no output created' in r.stderr, refused)
        n += 1
    return n + 4


@case
def dsd_effects(d, src):
    """After a DSD decode: thread count, buffer size, and the encoder."""
    n = 0
    chains = ['rate 48000', 'highpass 20', 'rate -v 44100 highpass 20 vol 0.9', 'remix 1,2 equalizer 1000 1q 3',
              'fade 0.01 0 0.05 treble 2', 'trim 0.05 0.1 bass 3', 'dither -s', 'highpass 20 dither -s']
    for name in ('dsd2.dsf', 'dsd1.dsf'):
        for e in chains:
            if 'remix' in e and name == 'dsd1.dsf':
                continue
            fmt = ['-b', '16'] if 'dither' in e else ['-e', 'float', '-b', '64']
            f64(src[name], *fmt, d / 'o.wav', *e.split())
            for more in ({'threads': 2}, {'threads': 5}, {'pre': ['--buffer', '400']}, {'pre': ['--buffer', '65536']},
                         {'env': {'SOX_DSD_PACKED_INPUT': '0'}}):
                pre = more.pop('pre', [])
                f64(*pre, src[name], *fmt, d / 'p.wav', *e.split(), **more)
                check((d / 'o.wav').read_bytes() == (d / 'p.wav').read_bytes(), f'{name} {e} {pre} {more}')
                n += 1
            # Close to the standard graph, which rounds every step to 32 bits.
            if 'dither' not in e:
                f64('-D', d / 'o.wav', '-e', 'signed-integer', '-b', '32', d / 'a.wav')
                sox('-D', src[name], '-b', '32', d / 'b.wav', *e.split())
                a, b = (struct.unpack(f'<{len(x) // 4}i', x) for x in (payload(d / 'a.wav'), payload(d / 'b.wav')))
                check(len(a) == len(b) and max(abs(x - y) for x, y in zip(a, b)) < 64, f'{name} {e}: {len(a)} {len(b)} '
                      f'{max(abs(x - y) for x, y in zip(a, b))}')
                n += 1
    for name in ('dsd2.dsf', 'i32.wav', 'f64.wav'):
        for e in ('rate 48000', 'highpass 20', 'vol 0.5 remix 1,2 2', 'trim 0.05 pad 0.01'):
            for out, extra in (('o.dsf', ['-r', '5644800']), ('o.dff', ['-r', '2822400', '--auto-headroom'])):
                room = extra[2:]
                layout = ['--dsd-layout', 'FL,FR'] if '1,2' in e else []
                f64(*layout, *room, src[name], *extra[:2], d / out, *e.split())
                one = (d / out).read_bytes()
                f64(*layout, *room, src[name], *extra[:2], d / out, *e.split(), threads=3)
                check(one == (d / out).read_bytes(), f'{name} {e} to {out}: thread count')
                n += 1
    return n


@case
def zero_spill(d, src):
    """Outside the derived reach a filtered decode has the reference words."""
    sox('-D', '-r', '88200', '-c', '2', '-n', '-b', '24', d / 'x.wav', 'synth', '2.4', 'sine', '997',
        'sine', '311', 'gain', '-3')
    sox(d / 'x.wav', '-r', '2822400', d / 'x.dsf')
    n = 0
    # The settle length of highpass 20 is half a second.
    for e, rate, zone in (('highpass 20', 88200, .65), ('rate 48000', 48000, .1), ('rate -v 44100', 44100, .1),
                          ('equalizer 300 1q 3 remix 1,2 2', 88200, .1), ('rate 48000 highpass 20 vol 0.5', 48000, .65)):
        f64(d / 'x.dsf', '-e', 'float', '-b', '64', d / 'a.wav', *e.split())
        f64(d / 'x.dsf', '-e', 'float', '-b', '64', d / 'b.wav', *e.split(), env={'SOX_DSD_F64_REFERENCE': '1'})
        a, b = payload(d / 'a.wav'), payload(d / 'b.wav')
        differ = [i // 16 for i in range(0, len(a), 8) if a[i:i + 8] != b[i:i + 8]]
        frames = len(a) // 16
        check(len(a) == len(b) and differ and all(i < zone * rate or i >= frames - zone * rate for i in differ),
              f'{e}: differing frames {differ[:2]}..{differ[-2:]} of {frames}')
        n += 1
    return n


def dop_bits(path, channels):
    raw = payload(path)
    step = 3 * channels
    for c in range(channels):
        marks = raw[3 * c + 2::step]
        check(set(marks[0::2]) == {5} and set(marks[1::2]) == {0xfa}, 'DoP markers')
    out = bytearray()
    for f in range(0, len(raw), step):
        for hi in (1, 0):
            out += bytes(raw[f + 3 * c + hi] for c in range(channels))
    return bytes(out)


@case
def dop(d, src):
    """DoP carries the bits that the same binary64 encoder writes to DFF."""
    n = 0
    for name, ch in (('i24.wav', 2), ('f64.wav', 2), ('one.wav', 1)):
        for hz in ('2822400', '5644800'):
            for effects in ((), ('vol', '0.5', 'highpass', '20')):
                f64(src[name], '-r', hz, d / 'o.dff', *effects)
                b = (d / 'o.dff').read_bytes()
                at = 16
                while b[at:at + 4] != b'DSD ':
                    at += 12 + (struct.unpack_from('>Q', b, at + 4)[0] + 1 & ~1)
                size = struct.unpack_from('>Q', b, at + 4)[0]
                bits = b[at + 12:at + 12 + size]
                for out in ('o.wav', 'o.w64', 'o.aiff'):
                    f64(src[name], '-b', '24', d / out, *effects, 'pcmdsd', hz, 'dop', threads=2 if out == 'o.w64' else None)
                    wav = d / out
                    if out == 'o.aiff':
                        sox('-D', wav, '-b', '24', d / 'back.wav')
                        wav = d / 'back.wav'
                    got = dop_bits(wav, ch)
                    check(got[:len(bits)] == bits and len(got) - len(bits) < 4 * ch, f'{name} {hz} {effects} {out}')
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
