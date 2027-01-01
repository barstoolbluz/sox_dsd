#!/usr/bin/env python3
"""DSD decodes to destinations other than WAV.

A decode to FLAC, WavPack, AIFF or AU must give the samples, rate, channel
count and precision of the same decode to WAV. A lossy codec (MP3, MP2,
Vorbis, Opus) gets the rate that SoX substitutes for PCM input, with its warning,
and the level of the decode. Every destination carries mono and stereo; a
channel order that the destination cannot state is refused unless
--dsd-layout-loss warn is given. Refusals give their reason and create no
file. A format that the build cannot write is skipped, but a codec that
soxconfig.h beside the binary says is built must be writable.
Run from any directory with --sox <built binary>.
"""
from __future__ import annotations

from pathlib import Path as _DSDPath
import sys as _DSDSys
_DSD = _DSDPath(__file__).resolve().parent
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
        can = {e for e in ('flac', 'wv', 'aiff', 'au', 'mp3', 'mp2', 'ogg',
                           'opus') if writable(exe, d, e)}
        config = exe.parent / 'soxconfig.h'
        built = set()
        built_sndfile = False
        if config.is_file():
            text = config.read_text()
            built = {e for e, m in (('flac', 'HAVE_FLAC'), ('wv', 'HAVE_WAVPACK'),
                                    ('mp3', 'HAVE_LAME'), ('mp2', 'HAVE_TWOLAME'),
                                    ('ogg', 'HAVE_OGG_VORBIS'),
                                    ('opus', 'HAVE_OPUSENC'))
                     if f'#define {m} 1' in text}
            built_sndfile = '#define HAVE_SNDFILE 1' in text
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
        run(exe, d / 'tone.wav', '-r', '5644800', d / 'tone128.dsf')
        (d / 'dsd256.dsf').write_bytes(
            fixtures.make_dsf(fixtures.bits(FRAMES, 2, 'distinct'),
                              rate=44100 * 256))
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

        def same_as_wav(src, ext, pre=(), post=(), glob=()):
            ref, out = d / 'ref.wav', d / f'out.{ext}'
            for p in (ref, out):
                p.unlink(missing_ok=True)
            run(exe, *glob, src, *pre, ref, *post)
            run(exe, *glob, src, *pre, out, *post)
            check(header(exe, ref) == header(exe, out),
                  f'{ext} header {header(exe, out)} != wav {header(exe, ref)}')
            a, b = samples(exe, ref), samples(exe, out)
            check(len(a) > 0 and a == b, f'{ext} samples differ from wav')

        def refused(src, out, *args, why, flag=None, glob=(), post=()):
            out.unlink(missing_ok=True)
            err = run(exe, *glob, src, *args, out, *post, ok=False).stderr
            check(why in err, f'refusal without {why!r}: {err[-600:]!r}')
            check(not out.exists(), f'refusal created {out.name}')
            if flag:
                warn = run(exe, *flag, src, *args, out).stderr
                check(b'discarding DSD channel layout' in warn,
                      'no warning for the discarded layout')
                out.unlink()

        # OI-IO-01: libsndfile drops the bits that a file cannot hold; the
        # writer must round and clip first, as SoX's own writers do.
        def sndfile_rounds(src, ext, bits, precision, encoding):
            ref, out = d / 'ref.wav', d / f'out.{ext}'
            for p in (ref, out):
                p.unlink(missing_ok=True)
            said = []
            for p in (ref, out):
                err = run(exe, '-D', '--precision', precision, src, '-e', encoding,
                          '-b', bits, '-r', '88200', p).stderr
                said.append([x.split(b'clipped')[1].split(b';')[0] for x in err.splitlines()
                             if b'output clipped' in x])
            a, b = samples(exe, ref), samples(exe, out)
            check(len(a) > 0 and a == b, f'{ext} {encoding} {bits}-bit samples differ from wav')
            check(said[0] == said[1], f'{ext} clip reports: {said}')

        sndfile = {e for e in ('w64', 'caf', 'paf') if writable(exe, d, e)}
        if built_sndfile:
            case('w64 and caf are writable', lambda: check({'w64', 'caf'} <= sndfile, sndfile))
        run(exe, '-D', '-n', '-r', '88200', '-c', '2', '-b', '32', d / 'loud.wav',
            'synth', '0.1', 'sine', '997', 'sine', '1511')
        for ext, encoding, bits in (
                ('w64', 'signed-integer', '24'), ('w64', 'signed-integer', '16'),
                ('w64', 'unsigned-integer', '8'), ('w64', 'u-law', '8'), ('w64', 'a-law', '8'),
                ('w64', 'signed-integer', '32'),
                ('caf', 'signed-integer', '24'), ('caf', 'signed-integer', '16'),
                ('paf', 'signed-integer', '24')):
            for name in ('stereo.dsf', 'loud.wav'):
                for precision in ('32', '64'):
                    if ext not in sndfile or (encoding.endswith('law') and
                                              (precision == '64' or name == 'stereo.dsf')):
                        continue  # binary64 to companded WAV is refused
                    case(f'{name} to {encoding} {bits}-bit {ext} at precision {precision} '
                         'rounds as wav',
                         lambda a=(d / name, ext, bits, precision, encoding): sndfile_rounds(*a))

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

        identity = b'cannot carry named channel identity'
        case('codecs that soxconfig.h names are writable',
             lambda: check(built <= can, f'not writable: {sorted(built - can)}'))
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
            case('quad DSF to flac keeps FLAC\'s quad order',
                 lambda: same_as_wav(d / 'quad.dsf', 'flac'))
            # FLAC's 6-channel order has side, not back, left and right.
            case('5.1 with side channels to flac',
                 lambda: same_as_wav(d / 'six.dsf', 'flac', glob=(
                     '--dsd-layout', 'FL,FR,FC,LFE,SL,SR')))
            case('5.1 with back channels to flac needs --dsd-layout-loss warn',
                 lambda: refused(d / 'six.dsf', d / 'x.flac', why=identity,
                                 flag=('--dsd-layout-loss', 'warn')))
            # libFLAC before 1.4.0 stops at 24 bits: the writer must say so.
            wide = subprocess.run([str(exe), '-n', '-b', '32', d / 'p32.flac',
                                   'trim', '0', '0.01'], capture_output=True)
            case('32-bit flac is written, or refused before output',
                 (lambda: same_as_wav(d / 'stereo.dsf', 'flac', ('-b', '32')))
                 if wide.returncode == 0 else
                 (lambda: refused(d / 'stereo.dsf', d / 'x.flac', '-b', '32',
                                  why=b'needs libFLAC 1.4.0')))
            case('a rate above 1048575 Hz is refused for flac before output',
                 lambda: refused(d / 'dsd1024.dsf', d / 'x.flac',
                                 '--decode', 'wideband',
                                 why=b'flac encodes at most 1048575 Hz'))
            case('9 channels are refused for flac before output',
                 lambda: refused(d / 'stereo.dsf', d / 'x.flac',
                                 why=b'flac encodes at most 8 channels',
                                 post=('remix', '1', '2', '1', '2', '1', '2',
                                       '1', '2', '1')))
            case('a writer that fails when it starts leaves no file',
                 lambda: refused(d / 'stereo.dsf', d / 'x.flac', '-C', '99',
                                 why=b'compression level'))
            def failed_open_existing():
                old = d / 'existing.flac'
                old.write_bytes(b'')
                run(exe, d / 'stereo.dsf', '-C', '99', old, ok=False)
                check(old.is_file(), 'failed open removed an existing file')
                if os.name != 'nt':
                    link = d / 'link.flac'
                    link.symlink_to(old)
                    run(exe, d / 'stereo.dsf', '-C', '99', link, ok=False)
                    check(link.is_symlink() and old.is_file(), 'failed open removed a link or its target')
            case('failed open preserves existing files and links', failed_open_existing)
        if 'wv' in can:
            case('quad DSF to wv needs --dsd-layout-loss warn',
                 lambda: refused(d / 'quad.dsf', d / 'x.wv', why=identity,
                                 flag=('--dsd-layout-loss', 'warn')))
            case('wv plan has the requested precision',
                 lambda: check(json.loads(run(exe, '--plan', d / 'stereo.dsf',
                                              '-b', '16', d / 'p.wv').stdout)
                               ['output']['bits_per_sample'] == 16,
                               'plan precision'))
        if 'aiff' in can:
            case('5.1 DSF to aiff needs --dsd-layout-loss warn',
                 lambda: refused(d / 'six.dsf', d / 'x.aiff', why=identity,
                                 flag=('--dsd-layout-loss', 'warn')))

        for ext, rate in (('mp3', 48000), ('mp2', 48000), ('opus', 48000)):
            if ext in can:
                case(f'stereo DSF to {ext} at the substituted rate',
                     lambda ext=ext, rate=rate: lossy(ext, rate))
        if 'mp3' in can:
            case('stereo DSF to mp3 at an explicit rate, no warning',
                 lambda: lossy('mp3', 44100, ('-r', '44100'), warned=False))
            case('mp3 with -b 16 is refused before output',
                 lambda: refused(d / 'stereo.dsf', d / 'x.mp3', '-b', '16',
                                 why=b'unsupported by mp3'))
            case('6 channels are refused for mp3 before output',
                 lambda: refused(d / 'six.dsf', d / 'x.mp3',
                                 why=b'mp3 encodes at most 2 channels',
                                 glob=('--dsd-layout-loss', 'warn')))
            case('a DSD64 and DSD128 sequence to mp3 gets one rate',
                 lambda: (run(exe, '--combine', 'sequence', d / 'tone.dsf',
                              d / 'tone128.dsf', d / 'seq.mp3'),
                          check(header(exe, d / 'seq.mp3')[0] == '48000',
                                'sequence rate')))
            case('the plan for mp3 has the substituted rate',
                 lambda: check(json.loads(run(exe, '--plan', d / 'stereo.dsf',
                                              d / 'p.mp3').stdout)
                               ['output']['rate_hz'] == 48000, 'plan rate'))
        if 'ogg' in can:
            case('stereo DSF to ogg at the decode rate',
                 lambda: lossy('ogg', 88200, warned=False))
            case('5.1 DSF to ogg needs --dsd-layout-loss warn',
                 lambda: refused(d / 'six.dsf', d / 'x.ogg', why=identity,
                                 flag=('--dsd-layout-loss', 'warn')))
            case('a DSD256 decode to ogg above 200 kHz is refused before output',
                 lambda: refused(d / 'dsd256.dsf', d / 'x.ogg',
                                 why=b'vorbis encodes at most 200000 Hz'))
            case('a DSD256 decode to ogg at -r 192000',
                 lambda: (run(exe, d / 'dsd256.dsf', '-r', '192000', d / 'y.ogg'),
                          check(header(exe, d / 'y.ogg')[0] == '192000',
                                'ogg rate')))

        if 'opus' in can:
            case('opus without comments (--comment "")',
                 lambda: (run(exe, d / 'stereo.dsf', '--comment', '', d / 'nc.opus'),
                          check(header(exe, d / 'nc.opus')[0] == '48000',
                                'opus rate')))
            case('opus with -b 16 is refused before output',
                 lambda: refused(d / 'stereo.dsf', d / 'x.opus', '-b', '16',
                                 why=b'unsupported by opus'))
            case('9 channels are refused for opus before output',
                 lambda: refused(d / 'stereo.dsf', d / 'x.opus',
                                 why=b'opus encodes at most 8 channels',
                                 post=('remix', '1', '2', '1', '2', '1', '2',
                                       '1', '2', '1')))
            case('5.1 DSF to opus needs --dsd-layout-loss warn',
                 lambda: refused(d / 'six.dsf', d / 'x.opus', why=identity,
                                 flag=('--dsd-layout-loss', 'warn')))

        case('stereo DSF to the null output',
             lambda: run(exe, d / 'stereo.dsf', '-n'))
        case('5.1 DSF to the null output needs --dsd-layout-loss warn',
             lambda: (check(identity in run(exe, d / 'six.dsf', '-n',
                                            ok=False).stderr, 'null refusal'),
                      run(exe, '--dsd-layout-loss', 'warn', d / 'six.dsf', '-n')))

    skipped = sorted({'flac', 'wv', 'aiff', 'au', 'mp3', 'mp2', 'ogg',
                      'opus'} - can)
    print(json.dumps({'passed': passed, 'failed': failed,
                      'skipped_formats': skipped}))
    return 1 if failed else 0


if __name__ == '__main__':
    raise SystemExit(main())
