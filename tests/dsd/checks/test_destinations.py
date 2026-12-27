#!/usr/bin/env python3
"""DSD decodes to destinations other than WAV.

A decode to FLAC, WavPack, AIFF or AU must give the samples, rate, channel
count and precision of the same decode to WAV. A lossy codec (MP3, MP2,
Vorbis) gets the rate that SoX substitutes for PCM input, with its warning,
and the level of the decode. Every destination carries mono and stereo; a
channel order that the destination cannot state is refused unless
--dsd-layout-loss warn is given, and a refusal creates no file. Cases for a
format that the build cannot write are skipped.
Run from any directory with --sox <built binary>.
"""
from __future__ import annotations

from pathlib import Path as _DSDPath
import sys as _DSDSys
_DSD = _DSDPath(__file__).resolve().parents[1]
_DSDSys.path[:0] = [str(_DSD / _part) for _part in
                    ('support', 'phases', 'generators', 'qualification',
                     'benchmarks', 'checks')] + [str(_DSD)]

import argparse
import array
import json
import math
import os
from pathlib import Path
import subprocess
import tempfile

from reference import fixtures

FRAMES = 2822400 // 10          # 0.1 s at DSD64


def check(c, why):
    if not c:
        raise AssertionError(why)


def run(exe, *args, ok=True):
    # -R: repeatable dither, so that two decodes can be compared.
    lead = [] if args and args[0] == '--i' else ['-R']
    proc = subprocess.run([str(exe), *lead, *map(str, args)], capture_output=True,
                          timeout=300, env={**os.environ, 'OMP_NUM_THREADS': '1'})
    check((proc.returncode == 0) == ok,
          f'{args}: unexpected exit {proc.returncode}: {proc.stderr[-1200:]!r}')
    return proc


def header(exe, path):
    return tuple(run(exe, '--i', flag, path).stdout.decode().split()[0]
                 for flag in ('-r', '-c', '-b', '-s'))


def samples(exe, path):
    return run(exe, path, '-t', 's32', '-').stdout


def rms_db(raw):
    a = array.array('i')
    a.frombytes(raw)
    return 10 * math.log10(sum(float(v) * v for v in a) / len(a) / 2.0**62)


def writable(exe, d, ext):
    """Whether this build writes ext: a short PCM file must convert to it."""
    out = d / f'probe.{ext}'
    proc = subprocess.run([str(exe), '-n', '-r', '44100', '-c', '2', out,
                           'synth', '0.01', 'sine', '1000'],
                          capture_output=True)
    return proc.returncode == 0 and out.exists()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--sox', type=Path, required=True)
    exe = ap.parse_args().sox.resolve()
    check(exe.exists(), f'missing executable: {exe}')
    passed = failed = 0
    with tempfile.TemporaryDirectory(prefix='sox-dsd-dest-') as td:
        d = Path(td)
        can = {e for e in ('flac', 'wv', 'aiff', 'au', 'mp3', 'mp2', 'ogg')
               if writable(exe, d, e)}
        two = fixtures.bits(FRAMES, 2, 'distinct')
        (d / 'stereo.dsf').write_bytes(fixtures.make_dsf(two))
        (d / 'stereo.dff').write_bytes(fixtures.make_dff(two))
        (d / 'mono.dsf').write_bytes(
            fixtures.make_dsf(fixtures.bits(FRAMES, 1, 'distinct')))
        # DSF channel types 7 (5.1: FL FR FC LFE BL BR) and 4 (quad:
        # FL FR BL BR).
        (d / 'six.dsf').write_bytes(
            fixtures.make_dsf(fixtures.bits(FRAMES, 6, 'distinct')))
        (d / 'quad.dsf').write_bytes(
            fixtures.make_dsf(fixtures.bits(FRAMES, 4, 'distinct')))
        # A 1 kHz tone for the lossy codecs, which remove high frequencies.
        run(exe, '-n', '-r', '88200', '-c', '2', '-b', '24', d / 'tone.wav',
            'synth', '0.5', 'sine', '1000', 'vol', '0.5')
        run(exe, d / 'tone.wav', '-r', '2822400', d / 'tone.dsf')
        (d / 'dsd1024.dsf').write_bytes(
            fixtures.make_dsf(fixtures.bits(FRAMES, 2, 'distinct'),
                              rate=44100 * 1024))

        def case(name, fn):
            nonlocal passed, failed
            try:
                fn()
                passed += 1
                print(f'PASS {name}')
            except AssertionError as e:
                failed += 1
                print(f'FAIL {name}: {e}')

        def same_as_wav(src, ext, pre=(), post=()):
            ref, out = d / 'ref.wav', d / f'out.{ext}'
            for p in (ref, out):
                p.unlink(missing_ok=True)
            run(exe, src, *pre, ref, *post)
            run(exe, src, *pre, out, *post)
            check(header(exe, ref) == header(exe, out),
                  f'{ext} header {header(exe, out)} != wav {header(exe, ref)}')
            a, b = samples(exe, ref), samples(exe, out)
            check(len(a) > 0 and a == b, f'{ext} samples differ from wav')

        def refused(src, out, *args, flag=None):
            out.unlink(missing_ok=True)
            run(exe, src, *args, out, ok=False)
            check(not out.exists(), f'refusal created {out.name}')
            if flag:
                warn = run(exe, *flag, src, *args, out).stderr
                check(b'discarding DSD channel layout' in warn,
                      'no warning for the discarded layout')
                out.unlink()

        def lossy(ext, rate, pre=(), warned=True):
            ref, out = d / 'ref.wav', d / f'out.{ext}'
            for p in (ref, out):
                p.unlink(missing_ok=True)
            err = run(exe, d / 'tone.dsf', *pre, out).stderr
            check((b"can't encode at" in err) == warned,
                  f'rate warning {"missing" if warned else "unexpected"}: {err!r}')
            got = header(exe, out)
            check(got[:2] == (str(rate), '2'), f'{ext} rate, channels {got[:2]}')
            run(exe, d / 'tone.dsf', '-r', rate, ref)
            level = rms_db(samples(exe, out)), rms_db(samples(exe, ref))
            # Encoder delay and padding lower the level by about 0.7 dB.
            check(abs(level[0] - level[1]) < 1.0,
                  f'{ext} level {level[0]:.2f} dB, wav {level[1]:.2f} dB')

        stereo_options = [((), ()), (('-b', '16'), ()), (('-r', '44100'), ()),
                          (('--decode', 'wideband'), ()),
                          (('-b', '16'), ('rate', '-u', '88200'))]
        for ext in sorted(can & {'flac', 'wv', 'aiff', 'au'}):
            options = list(stereo_options)
            if ext == 'flac':
                options.append((('-b', '16', '-C', '8'), ('rate', '-u', '88200')))
            for pre, post in options:
                case(f'stereo DSF to {ext} {" ".join(pre + post)}',
                     lambda pre=pre, post=post, ext=ext:
                     same_as_wav(d / 'stereo.dsf', ext, pre, post))
            for src in ('stereo.dff', 'mono.dsf'):
                case(f'{src} to {ext}',
                     lambda src=src, ext=ext: same_as_wav(d / src, ext))
        if 'wv' in can:
            case('six.dsf (5.1, back left and right) to wv',
                 lambda: same_as_wav(d / 'six.dsf', 'wv'))

        if 'flac' in can:
            # FLAC's 6-channel order has side, not back, left and right.
            case('5.1 with back channels to flac needs --dsd-layout-loss warn',
                 lambda: refused(d / 'six.dsf', d / 'x.flac',
                                 flag=('--dsd-layout-loss', 'warn')))
            case('quad DSF to flac keeps FLAC\'s quad order',
                 lambda: same_as_wav(d / 'quad.dsf', 'flac'))
            case('32-bit flac is refused before output',
                 lambda: refused(d / 'stereo.dsf', d / 'x.flac', '-b', '32'))
            case('a rate above 1048575 Hz is refused for flac before output',
                 lambda: refused(d / 'dsd1024.dsf', d / 'x.flac',
                                 '--decode', 'wideband'))
        if 'wv' in can:
            case('quad DSF to wv needs --dsd-layout-loss warn',
                 lambda: refused(d / 'quad.dsf', d / 'x.wv',
                                 flag=('--dsd-layout-loss', 'warn')))
            case('wv plan has the requested precision',
                 lambda: check(json.loads(run(exe, '--plan', d / 'stereo.dsf',
                                              '-b', '16', d / 'p.wv').stdout)
                               ['output']['bits_per_sample'] == 16,
                               'plan precision'))
        if 'aiff' in can:
            case('5.1 DSF to aiff needs --dsd-layout-loss warn',
                 lambda: refused(d / 'six.dsf', d / 'x.aiff',
                                 flag=('--dsd-layout-loss', 'warn')))

        for ext, rate in (('mp3', 48000), ('mp2', 48000)):
            if ext in can:
                case(f'stereo DSF to {ext} at the substituted rate',
                     lambda ext=ext, rate=rate: lossy(ext, rate))
        if 'mp3' in can:
            case('stereo DSF to mp3 at an explicit rate, no warning',
                 lambda: lossy('mp3', 44100, ('-r', '44100'), warned=False))
            case('mp3 with -b 16 is refused before output',
                 lambda: refused(d / 'stereo.dsf', d / 'x.mp3', '-b', '16'))
        if 'ogg' in can:
            case('stereo DSF to ogg at the decode rate',
                 lambda: lossy('ogg', 88200, warned=False))
            case('5.1 DSF to ogg needs --dsd-layout-loss warn',
                 lambda: refused(d / 'six.dsf', d / 'x.ogg',
                                 flag=('--dsd-layout-loss', 'warn')))

        case('stereo DSF to the null output',
             lambda: run(exe, d / 'stereo.dsf', '-n'))
        case('5.1 DSF to the null output needs --dsd-layout-loss warn',
             lambda: (run(exe, d / 'six.dsf', '-n', ok=False),
                      run(exe, '--dsd-layout-loss', 'warn', d / 'six.dsf', '-n')))

    skipped = sorted({'flac', 'wv', 'aiff', 'au', 'mp3', 'mp2', 'ogg'} - can)
    print(json.dumps({'passed': passed, 'failed': failed,
                      'skipped_formats': skipped}))
    return 1 if failed else 0


if __name__ == '__main__':
    raise SystemExit(main())
