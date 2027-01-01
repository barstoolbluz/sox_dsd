#!/usr/bin/env python3
"""OI-W7-03: a failed job reports the same for every thread count.

Every failure that a user can cause is made here: an overload with
--dsd-clip error in one or both channels, at every rate and for every
encoder, a word that is not finite, a damaged FLAC source, and a reconstructed
excursion; at standard precision, a decode that fails in the lane source, in the
input adapter or behind it, and a graph that ends early. The messages and the --report file with 1, 2 and 5 threads must be
equal: the failed frame, its channel and cause, what was read, made and
written before it, and the source statistics. Worker counts and seconds are
facts of a run and are left out. The failed frame must also be the first one.
"""
from __future__ import annotations

import argparse
import json
import math
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile

VOLATILE = re.compile(r'(seconds|_workers_|worker_calls)')


def check(ok, why):
    if not ok:
        raise AssertionError(why)


def wav(path, rate, frames, fn):
    body = b''.join(struct.pack('<2d', fn(i, 0), fn(i, 1)) for i in range(frames))
    path.write_bytes(b'RIFF' + struct.pack('<I', 36 + len(body)) + b'WAVEfmt ' +
                     struct.pack('<IHHIIHH', 16, 3, 2, rate, rate * 16, 16, 64) + b'data' +
                     struct.pack('<I', len(body)) + body)


def differences(a, b, at=''):
    if VOLATILE.search(at):
        return
    if isinstance(a, dict) and isinstance(b, dict):
        for k in sorted({*a, *b}):
            yield from differences(a.get(k), b.get(k), f'{at}.{k}')
    elif isinstance(a, list) and isinstance(b, list) and len(a) == len(b):
        for i, (x, y) in enumerate(zip(a, b)):
            yield from differences(x, y, f'{at}[{i}]')
    elif a != b:
        yield f'{at}: {a!r} {b!r}'


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--sox', type=Path, required=True)
    sox = ap.parse_args().sox.resolve()
    failed = cases = 0
    with tempfile.TemporaryDirectory(prefix='sox-failure-') as td:
        d = Path(td)
        env0 = {k: v for k, v in os.environ.items() if not k.startswith(('SOX_', 'OMP_'))}

        def make(*args):
            subprocess.run([sox, '-R', *map(str, args)], check=True, env=env0, capture_output=True)

        def tone(i, c):
            return .2 * math.sin(i * .05 + c)

        n = 40000
        # An overload in channel 2 first, and in channel 1 later.
        wav(d / 'first.wav', 44100, n, lambda i, c: 3. if c == 0 and 30000 <= i < 30100 else tone(i, c))
        wav(d / 'both.wav', 44100, n, lambda i, c: 3. if (c == 1 and 30000 <= i < 30100) or
            (c == 0 and 30700 <= i < 30800) else tone(i, c))
        wav(d / 'huge.wav', 44100, n, lambda i, c: 1.7e308 * (-1) ** (i // 7) if c == 1 and i >= 30000 else tone(i, c))
        wav(d / 'nan.wav', 44100, n, lambda i, c: math.nan if c == 1 and i == 30000 else tone(i, c))
        wav(d / 'quiet.wav', 88200, 2 * n, tone)
        make(d / 'both.wav', '-r', '96000', '-e', 'float', '-b', '64', d / 'both96.wav')
        make(d / 'quiet.wav', '-r', '2822400', d / 'quiet.dsf')
        make('--precision', '64', d / 'both.wav', '-r', '2822400', d / 'loud.dsf')
        make(d / 'quiet.wav', '-b', '24', d / 'bad.flac')
        raw = bytearray((d / 'bad.flac').read_bytes())
        at = len(raw) * 2 // 3
        raw[at:at + 40] = bytes(40)
        (d / 'bad.flac').write_bytes(raw)
        # Ones in channel 2: a reconstructed excursion.
        raw = bytearray((d / 'quiet.dsf').read_bytes())
        blocks = (len(raw) - 92) // 8192
        for k in range(blocks * 6 // 10, blocks * 6 // 10 + 3):
            raw[92 + (2 * k + 1) * 4096:92 + (2 * k + 2) * 4096] = b'\xff' * 4096
        (d / 'hot.dsf').write_bytes(raw)

        def case(name, args, want, precision='64', rc=2, stdin=None):
            nonlocal failed, cases
            cases += 1
            seen = []
            for threads in (1, 2, 5):
                report = d / 'report.json'
                report.unlink(missing_ok=True)
                r = subprocess.run([sox, '-R', '--multi-threaded', '--precision', precision, '--report', report,
                                    *map(str, args)], env={**env0, 'OMP_NUM_THREADS': str(threads)},
                                   input=stdin, capture_output=True)
                doc = json.loads(report.read_text())
                doc.pop('warnings', None)
                lines = [x for x in r.stderr.decode('utf-8', 'replace').splitlines() if 'workers requested' not in x]
                seen.append((r.returncode, lines, doc))
            first = seen[0]
            bad = []
            if first[0] != rc or not re.search(want, '\n'.join(first[1])):
                bad.append(f'rc {first[0]}, no {want!r} in {first[1][-3:]}')
            for threads, other in zip((2, 5), seen[1:]):
                if first[:2] != other[:2]:
                    bad.append(f'{threads} threads: {[x for x in zip(first[1], other[1]) if x[0] != x[1]][:2]}')
                bad += [f'{threads} threads: {x}' for x in list(differences(first[2], other[2]))[:5]]
            failed += bool(bad)
            print('FAIL' if bad else 'PASS', name, *bad, sep='\n    ' if bad else ' ', flush=True)

        out = d / 'o.dsf'
        strict = ('--dsd-clip', 'error')
        for m in (1, 2, 4, 8, 16):
            case(f'overload, channel 1, DSD{64 * m}', [*strict, d / 'first.wav', '-r', 2822400 * m, out],
                 r'source frame 29999\n.*channel 0,')
            case(f'overload, channel 2 first, DSD{64 * m}', [*strict, d / 'both.wav', '-r', 2822400 * m, out],
                 r'source frame 29999\n.*channel 1,')
        for e in ('sdm7', 'sdm10', 'sdm12'):
            case(f'overload, {e}', [*strict, '--encode', e, d / 'both.wav', '-r', 2822400, out],
                 r'source frame 29999\n.*channel 1,')
        case('overload, 96 kHz to the 44.1 kHz family', [*strict, d / 'both96.wav', '-r', 5644800, out],
             'interpolation overload')
        case('overload, effects', [*strict, d / 'both.wav', '-r', 5644800, out, 'bass', 1], 'interpolation overload')
        case('overload, transcode', [*strict, d / 'loud.dsf', '-r', 5644800, out], 'interpolation overload')
        for where in ([], ['bass', 1]):
            for auto in ([], ['--auto-headroom']):
                case(f'word not finite {auto} {where}', [*auto, d / 'nan.wav', '-r', 5644800, out, *where], 'NUMERIC')
                case(f'damaged FLAC {auto} {where}', [*auto, d / 'bad.flac', '-r', 5644800, out, *where], 'read.*IO')
        for m in (1, 4):
            case(f'the filters overflow, DSD{64 * m}', [d / 'huge.wav', '-r', 2822400 * m, out], 'nonfinite input')
        pcm = ['-e', 'float', '-b', 64, d / 'o.wav']
        for rate in (44100, 88200, 192000):
            case(f'excursion, decode to {rate}', [*strict, d / 'hot.dsf', '-r', rate, *pcm], r'excursion at frame \d+ channel 1')
        case('excursion, wideband', [*strict, '--decode', 'wideband', d / 'hot.dsf', '-r', 88200, '-b', 24, d / 'o.wav'],
             'excursion at frame')
        case('excursion, effects', [*strict, d / 'hot.dsf', '-r', 88200, *pcm, 'highpass', 20], 'excursion at frame')
        case('excursion, effects and encoder', [*strict, d / 'hot.dsf', '-r', 5644800, out, 'bass', 1], 'excursion at frame')
        for auto in ([], ['--auto-headroom']):
            case(f'excursion, transcode {auto}', [*auto, *strict, d / 'hot.dsf', '-r', 5644800, out], 'excursion at frame')
        # The worker team of the standard-precision decode (OI-PERF-05).
        short = bytearray((d / 'hot.dsf').read_bytes())
        short = bytes(short[:len(short) * 2 // 5])
        std, wav24 = {'precision': '32'}, ['-b', 24, d / 'o.wav']
        hot, quiet = d / 'hot.dsf', d / 'quiet.dsf'
        for rate in (44100, 96000, 352800):
            case(f'standard, excursion, {rate}', [*strict, hot, '-r', rate, *wav24],
                 'dsd-clip error: channel 1,', **std)
        case('standard, excursion before the encoder', [*strict, hot, '-r', 5644800, out, 'bass', 1],
             'dsd-clip error: channel 1,', **std)
        case('standard, excursion in an input adapter', [*strict, '-v', 1.5, hot, '-r', 88200, *wav24],
             'dsd-clip error in input adapter', **std)
        case('standard, excursion, mixing', [*strict, '-m', '-v', 1, quiet, '-v', 1.5, hot, '-r', 88200, *wav24],
             'dsd-clip error in input adapter', **std)
        for args in (['-t', 'dsf', '-'], ['-v', .9, '-t', 'dsf', '-'], ['-m', quiet, '-t', 'dsf', '-']):
            lane = args[0] == '-t'  # the lane source takes the end as it comes (OI-IO-13)
            case(f'standard, source cut short, {args[0]}', [*args, '-r', 88200, *wav24],
                 '' if lane else 'premature', stdin=short, rc=0 if lane else 2, **std)
        for args in ([quiet], ['-v', .9, quiet], ['-m', quiet, quiet], [quiet, quiet]):
            case(f'standard, the graph ends early, {len(args)}', [*args, '-r', 88200, *wav24, 'trim', 0, .4], '', rc=0, **std)
        case('standard, disk full', [quiet, '-r', 88200, '-t', 'wav', '-b', 24, '/dev/full'], 'write failed', **std)
    print(f'{"FAIL" if failed else "PASS"} failure reports: {cases} cases, {failed} failed')
    return bool(failed)


if __name__ == '__main__':
    sys.exit(main())
