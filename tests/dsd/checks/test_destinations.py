#!/usr/bin/env python3
"""DSD decodes to destinations other than WAV.

A decode to FLAC or WavPack must give the samples, rate, channel count and
precision of the same decode to WAV. A channel order that the destination
cannot state is refused, and a refusal creates no file. Codec cases are
skipped when the build lacks the codec.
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
import json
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
    return tuple(run(exe, '--i', flag, path).stdout.split()[0]
                 for flag in ('-r', '-c', '-b', '-s'))


def samples(exe, path):
    return run(exe, path, '-t', 's32', '-').stdout


def writable(exe):
    text = subprocess.run([str(exe), '--help'], capture_output=True,
                          text=True).stdout
    line = next((l for l in text.splitlines()
                 if l.startswith('AUDIO FILE FORMATS:')), '')
    return set(line.split(':', 1)[1].split()) if line else set()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--sox', type=Path, required=True)
    exe = ap.parse_args().sox.resolve()
    check(exe.exists(), f'missing executable: {exe}')
    formats = writable(exe)
    codecs = [e for e in ('flac', 'wv') if e in formats]
    passed = failed = 0
    with tempfile.TemporaryDirectory(prefix='sox-dsd-dest-') as td:
        d = Path(td)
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

        for ext in codecs:
            options = [((), ()), (('-b', '16'), ()), (('-r', '44100'), ()),
                       (('--decode', 'wideband'), ()),
                       (('-b', '16'), ('rate', '-u', '88200'))]
            if ext == 'flac':
                options.append((('-b', '16', '-C', '8'), ('rate', '-u', '88200')))
            for pre, post in options:
                case(f'stereo DSF to {ext} {" ".join(pre + post)}',
                     lambda pre=pre, post=post, ext=ext:
                     same_as_wav(d / 'stereo.dsf', ext, pre, post))
            for src in ('stereo.dff', 'mono.dsf'):
                case(f'{src} to {ext}',
                     lambda src=src, ext=ext: same_as_wav(d / src, ext))

        if 'wv' in codecs:
            case('six.dsf (5.1, back left and right) to wv',
                 lambda: same_as_wav(d / 'six.dsf', 'wv'))
        if 'flac' in codecs:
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
        if 'wv' in codecs:
            case('quad DSF to wv needs --dsd-layout-loss warn',
                 lambda: refused(d / 'quad.dsf', d / 'x.wv',
                                 flag=('--dsd-layout-loss', 'warn')))
            case('wv plan has the requested precision',
                 lambda: check(json.loads(run(exe, '--plan', d / 'stereo.dsf',
                                              '-b', '16', d / 'p.wv').stdout)
                               ['output']['bits_per_sample'] == 16,
                               'plan precision'))

    skipped = sorted({'flac', 'wv'} - set(codecs))
    print(json.dumps({'passed': passed, 'failed': failed,
                      'skipped_codecs': skipped}))
    return 1 if failed or not passed and not skipped else 0


if __name__ == '__main__':
    raise SystemExit(main())
