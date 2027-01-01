#!/usr/bin/env python3
"""OI-W7-03, OI-W10-18: what a job claims as it goes is bounded.

Worker teams are optional: they take memory only if a bound of everything
that the job itself can still claim stays free (lsx_dsd_memory_optional in
src/libsox_i.c). -V4 prints the bytes claimed after that point and the bytes
kept for them, for the binary64 runners and for the standard-precision decode
on a team. The first must stay within the second for every route, clock
and rate, with 1, 2 and 6 channels, with codecs, and with the spool and the
output in memory. It must not depend on the length of the stream, and neither
must the resident size of a decode, at both precisions.
"""
from __future__ import annotations

import argparse
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--sox', type=Path, required=True)
    sox = str(ap.parse_args().sox.resolve())
    failed = cases = 0
    env = {k: v for k, v in os.environ.items() if not k.startswith(('SOX_', 'OMP_'))}
    env['OMP_NUM_THREADS'] = '2'
    shm = Path('/dev/shm')
    with tempfile.TemporaryDirectory(prefix='sox-growth-') as td, \
            tempfile.TemporaryDirectory(dir=shm if shm.is_dir() else None) as md:
        d, m = Path(td), Path(md)

        def make(*args):
            subprocess.run([sox, '-R', *map(str, args)], check=True, env=env, capture_output=True)

        def case(name, *args, precision=64):
            nonlocal failed, cases
            cases += 1
            r = subprocess.run([sox, '-R', '-V4', '--multi-threaded', '--precision', str(precision), *map(str, args)],
                               env=env, capture_output=True, text=True, errors='replace')
            got = re.search(r'memory after the optional claims: (\d+) of (\d+) bytes', r.stderr)
            grown = int(got[1]) if got else 0
            if r.returncode or not (got or precision == 64) or (got and grown > int(got[2])):
                failed += 1
                print('FAIL', name, r.returncode, got and got[0], r.stderr[-300:] if r.returncode else '', flush=True)
            return grown

        for ch in (1, 2, 6):
            make('-n', '-r', 44100, '-c', ch, '-b', 24, d / f'{ch}.wav', 'synth', 1, 'sine', 997, 'vol', .2)
            for clock in (1, 16):
                make('--precision', 64, d / f'{ch}.wav', '-r', 2822400 * clock, d / f'{ch}-{clock}.dff')
        worst = 0
        for ch in (1, 2, 6):
            for clock in (1, 16):
                dsd = d / f'{ch}-{clock}.dff'
                for rate in (44100, 48000, 96000, 192000, 384000, 705600):
                    worst = max(worst, case(f'decode {ch}ch DSD{64 * clock} to {rate}', dsd, '-r', rate,
                                            '-e', 'float', '-b', 64, d / 'o.wav') / ch)
                    for name, before, after in (('', (), ()), (', input volume', ('-v', .5), ()),
                                                (', effects', (), ('bass', 1, 'rate', 44100))):
                        worst = max(worst, case(f'standard decode {ch}ch DSD{64 * clock} to {rate}{name}',
                            '--dsd-layout-loss', 'warn', *before, dsd, '-r', rate, '-b', 24, d / 'o.wav', *after,
                            precision=32) / ch)
                if clock == 1:
                    for where in (d, m):
                        case(f'standard decode, encode {ch}ch', dsd, '-r', 5644800, where / 'o.dff', 'bass', 1,
                             precision=32)
                for to in (1, 2, 16):
                    if to != clock:
                        case(f'transcode {ch}ch {clock} to {to}', dsd, '-r', 2822400 * to, d / 'o.dff')
                for ext in ('flac', 'wv', 'w64'):
                    case(f'decode {ch}ch DSD{64 * clock} to {ext}', '--dsd-layout-loss', 'warn', dsd, '-r', 192000, '-b', 24, d / f'o.{ext}')
                    case(f'effects {ch}ch DSD{64 * clock} to {ext} in memory', '--dsd-layout-loss', 'warn', dsd, '-r', 192000, '-b', 24,
                         m / f'o.{ext}', 'bass', 1)
            for to in (1, 16):
                for where in (d, m):
                    case(f'encode {ch}ch to {to}', d / f'{ch}.wav', '-r', 2822400 * to, where / 'o.dff')
                    case(f'AUTO encode {ch}ch to {to}', '--auto-headroom', '--temp', where, d / f'{ch}.wav',
                         '-r', 2822400 * to, where / 'o.dff')
                    case(f'AUTO effects {ch}ch to {to}', '--auto-headroom', '--temp', where, d / f'{ch}.wav',
                         '-r', 2822400 * to, where / 'o.dff', 'bass', 1)
        # The length does not matter.
        for seconds in (2, 12):
            make('-n', '-r', 44100, '-c', 1, '-b', 24, d / 'x.wav', 'synth', seconds, 'sine', 997, 'vol', .2)
            make(d / 'x.wav', '-r', 2822400, d / f'{seconds}s.dsf')

        def resident(*args):
            pid = os.fork()
            if not pid:
                null = os.open('/dev/null', os.O_WRONLY)
                os.dup2(null, 1), os.dup2(null, 2)
                os.execve(sox, [sox, '-R', *map(str, args)], {**env, 'OMP_NUM_THREADS': '1'})
            _, status, used = os.wait4(pid, 0)
            return used.ru_maxrss / 1024 if not status else 1e9

        for precision in (32, 64):
            for rate in (96000, 192000, 705600):
                cases += 1
                a, b = (resident('--precision', precision, d / f'{s}s.dsf', '-r', rate, '-b', 24, d / 'o.wav')
                        for s in (2, 12))
                if b > a + 8:
                    failed += 1
                    print(f'FAIL precision {precision} to {rate}: {a:.0f} MiB for 2 s, {b:.0f} MiB for 12 s')
    print(f'largest growth per channel of a decode: {worst / 2**20:.1f} MiB')
    print(f'{"FAIL" if failed else "PASS"} mandatory growth: {cases} cases, {failed} failed')
    return bool(failed)


if __name__ == '__main__':
    sys.exit(main())
