#!/usr/bin/env python3
"""OI-PERF-05: the standard-precision decode on a worker team.

Every DSD source of the standard effects graph decodes on the team of the
binary64 runners: the lane source (one source, or several in a row) and the
input adapters (mixing, input volume). With several effects chains the channels
stay one flow each, in parallel: the next chain starts where the last one
stopped reading the source, which a team reads ahead. The output bytes
must be the same for 1, 2, 3 and 5 threads and without --multi-threaded, and
those of --reference where one is given; the team must have the threads asked
for.
"""
from __future__ import annotations

import argparse
import hashlib
import math
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile


def tone(path, rate, channels, seconds):
    n = int(rate * seconds)
    body = b''.join(struct.pack('<h', int(9000 * math.sin(i * (.031 + .013 * c)) + 4000 * math.sin(i * 1e-6 * i)))
                    for i in range(n) for c in range(channels))
    path.write_bytes(b'RIFF' + struct.pack('<I', 36 + len(body)) + b'WAVEfmt ' +
                     struct.pack('<IHHIIHH', 16, 1, channels, rate, rate * channels * 2, channels * 2, 16) +
                     b'data' + struct.pack('<I', len(body)) + body)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--sox', type=Path, required=True)
    ap.add_argument('--reference', type=Path)
    a = ap.parse_args()
    sox = a.sox.resolve()
    failed = cases = 0
    env0 = {k: v for k, v in os.environ.items() if not k.startswith(('SOX_', 'OMP_'))}
    cpus = len(os.sched_getaffinity(0)) if hasattr(os, 'sched_getaffinity') else os.cpu_count() or 1
    with tempfile.TemporaryDirectory(prefix='sox-standard-') as td:
        d = Path(td)
        src = {}
        for name, channels, mult, seconds, ext in (('stereo', 2, 1, 3, 'dsf'), ('mono', 1, 1, 2, 'dsf'),
                ('six', 6, 1, 1, 'dff'), ('dff', 2, 1, 2, 'dff'), ('dsd128', 2, 2, 2, 'dsf'), ('dsd256', 2, 4, 1, 'dsf')):
            wav, src[name] = d / 'in.wav', d / f'{name}.{ext}'
            tone(wav, 44100, channels, seconds)
            subprocess.run([sox, '-R', wav, '-r', str(2822400 * mult), src[name]], check=True, env=env0, capture_output=True)

        def run(program, args, out, threads):
            env = {**env0, 'OMP_NUM_THREADS': str(threads or 1)}
            multi = ['--multi-threaded'] if threads else ['--single-threaded']
            r = subprocess.run([program, '-V3', '-R', *multi, *(str(x).replace('@', str(out)) for x in args)],
                               env=env, capture_output=True, text=True, errors='replace')
            h = hashlib.sha256()
            for f in sorted(d.glob('o*.' + out.suffix[1:])):
                h.update(f.name.encode() + f.read_bytes())
                f.unlink()
            m = re.search(r'DSD decode: (\d+) thread', r.stderr)
            return r.returncode, h.hexdigest(), int(m.group(1)) if m else 0

        def case(name, *args, ext='wav', team=True):
            nonlocal failed, cases
            cases += 1
            out, bad = d / f'o.{ext}', []
            base = run(sox, args, out, 0)
            if base[0]:
                bad.append(f'exit {base[0]}')
            for threads in (1, 2, 3, 5):
                got = run(sox, args, out, threads)
                if got[:2] != base[:2]:
                    bad.append(f'{threads} threads: not the output of one')
                if got[2] != (min(threads, cpus) if team else 0):
                    bad.append(f'{threads} threads: a team of {got[2]}')
            if a.reference and run(a.reference.resolve(), args, out, 0)[:2] != base[:2]:
                bad.append('not the output of the reference')
            failed += bool(bad)
            print('FAIL' if bad else 'PASS', name, *bad, sep='\n    ' if bad else ' ', flush=True)

        s, w24 = src['stereo'], ('-b', 24, '@')
        formats = subprocess.run([sox, '--help'], env=env0, capture_output=True, text=True).stdout
        formats = set(re.search(r'^AUDIO FILE FORMATS:(.*)$', formats, re.M)[1].split())
        for rate in (44100, 48000, 88200, 96000, 176400, 192000, 352800, 705600):
            case(f'decode to {rate}', s, '-r', rate, *w24)
            case(f'decode to {rate}, 16 bits', s, '-r', rate, '-b', 16, '@')
        case('decode to 32-bit float', s, '-e', 'float', '-b', 32, '@')
        case('wideband', '--decode', 'wideband', s, '-r', 96000, *w24)
        for name in ('mono', 'six', 'dff', 'dsd128', 'dsd256'):
            loss = ['--dsd-layout-loss', 'warn'] if name == 'six' else []
            case(name, *loss, src[name], '-r', 48000, *w24)
            case(f'{name}, gain', *loss, src[name], '-r', 88200, *w24, 'gain', -3)
        for buffer in (512, 1000, 131072):
            case(f'--buffer {buffer}', '--buffer', buffer, s, '-r', 96000, *w24)
        for effect in ('trim 1 1', 'trim 0 .5 : newfile : trim 0 .5', 'trim 0 .5 : trim 0 .5', 'pad 1 1', 'reverse',
                       'remix 2 1', 'remix 1', 'rate -v 48000 dither -s', 'highpass 30', 'reverb', 'norm -1',
                       'tempo 1.1', 'silence 1 0.1 1%', 'fade h 0.1 0 0.2', 'repeat 1', 'stat'):
            case(effect, s, *w24, *effect.split(), team=':' not in effect)
        # This writer depends on the blocks of the graph: no team. So does
        # mul, whose bytes are not even the same in two equal runs (OI-IO-15).
        if 'ogg' in formats:
            case('to ogg', s, '-r', 48000, '@', ext='ogg', team=False)
        for name in ('wv', 'flac', 'mp3', 'opus'):
            if name in formats:
                case(f'to {name}', s, '-r', 48000, '@', ext=name)
        case('two in a row', s, s, *w24)
        case('a sequence', '--combine', 'sequence', s, s, *w24)
        case('input volume', '-v', .5, s, *w24)
        case('mixing', '-m', s, src['dff'], *w24)
        case('merging', '-M', s, src['dff'], *w24)
        case('an effect and the encoder', s, '-r', 5644800, '@', 'bass', 1, ext='dsf')
    print(f'{"FAIL" if failed else "PASS"} standard decode on a team: {cases} cases, {failed} failed')
    return bool(failed)


if __name__ == '__main__':
    sys.exit(main())
