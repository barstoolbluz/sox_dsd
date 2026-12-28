#!/usr/bin/env python3
"""OI-W2-02: every implicit DSD-to-DSD transcode carries the numeric-zero
reference through the modulator-input path, in both precisions and for
every target encoder. An unpaired route is a failure, never a fallback.

The routes are the implicit transcodes only (no user effects). Same-rate
repacks have no encoder and are excluded. Sources are short synthetic
DSD files made by the candidate itself; this test checks route admission,
not numerical output (see tools/zs_matrix.py style comparisons for that).
"""
import argparse
import os
from pathlib import Path
import re
import subprocess
import tempfile

RATES = ('dsd64', 'dsd128', 'dsd256', 'dsd512', 'dsd1024')
# target name -> (extra args, -r rate, binary64 available)
TARGETS = {
    'dsd64': ([], 'dsd64', True),
    'sdm7': (['--encode', 'sdm7'], 'dsd64', True),
    'sdm10': (['--encode', 'sdm10'], 'dsd64', True),
    'sdm12': (['--encode', 'sdm12'], 'dsd64', True),
    'dsd128': ([], 'dsd128', True),
    'dsd256': ([], 'dsd256', True),
    'v1dsd256': (['--encode', 'encode.mastering.v1.dsd256'], 'dsd256', False),
    'dsd512': ([], 'dsd512', True),
    'v2dsd512': (['--encode', 'encode.mastering.v2.dsd512'], 'dsd512', False),
    'dsd1024': ([], 'dsd1024', True),
}
MARK = re.compile(rb'DSD transcode reference: (paired|unpaired)')

def clean_env():
    env = {k: v for k, v in os.environ.items()
           if not re.match(r'^(SOX_|LSX_|OMP_|GOMP_|P73_|ZS_)', k)}
    env.update(LC_ALL='C', OMP_NUM_THREADS='1')
    return env

def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--sox', type=Path, required=True)
    p.add_argument('--scratch', type=Path, default=None)
    p.add_argument('--seconds', default='0.02')
    a = p.parse_args()
    sox = str(a.sox.resolve())
    env = clean_env()
    failures, checked = [], 0
    with tempfile.TemporaryDirectory(prefix='zs-pairing-', dir=a.scratch) as tmp:
        root = Path(tmp)
        wav = root / 'source.wav'
        subprocess.run([sox, '-n', '-r', '88200', '-c', '2', '-b', '24', str(wav), 'synth',
                        a.seconds, 'sine', '997', 'sine', '1499', 'vol', '0.4'],
                       env=env, check=True, capture_output=True)
        for rate in RATES:
            src = root / f'source.{rate}.dsf'
            subprocess.run([sox, str(wav), '-r', rate, str(src)], env=env, check=True, capture_output=True)
        for rate in RATES:
            src = root / f'source.{rate}.dsf'
            for name, (extra, target, f64) in TARGETS.items():
                if target == rate:
                    continue  # same-rate repack: no encoder
                for prec in ([], ['--precision', '64']):
                    if prec and not f64:
                        continue
                    out = root / 'out.dsf'
                    out.unlink(missing_ok=True)
                    argv = [sox, '-V4', *prec, *extra, str(src), '-r', target, str(out)]
                    r = subprocess.run(argv, env=env, capture_output=True)
                    marks = MARK.findall(r.stderr)
                    label = f'{rate}->{name} {"p64" if prec else "default"}'
                    checked += 1
                    if r.returncode != 0:
                        tail = r.stderr.decode(errors='replace').strip().splitlines()[-1:]
                        failures.append(f'{label}: exit {r.returncode} {tail}')
                    elif marks != [b'paired']:
                        failures.append(f'{label}: pairing marks {marks}')
                    else:
                        print(f'PASS {label}: paired')
    for f in failures:
        print('FAIL', f)
    print(f'{checked} routes, {len(failures)} failures')
    assert not failures

if __name__ == '__main__':
    main()
