#!/usr/bin/env python3
"""OI-W2-02 phase 2: the zero-spill reference lane.

1. Admission: every DSD-input route below opens the lane, and each effect
   gets its documented class (dsd_lane.c). A supported effect that runs
   unpaired is a failure; the effects deferred to 2.0.1 (OI-W2-04) must
   report themselves as unpaired.
2. Buffer independence: the output bytes of each lane route are identical
   for several --buffer sizes (the pre-edge-fix rate effect was not).

Sources are short synthetic files made by the candidate itself. Numerical
equality with the pre-edge-fix reference (R15-C) outside the derived edge
zone is checked on the owner host with tools/zs_pcm.py and zs_matrix.py.
"""
import argparse
import hashlib
import os
from pathlib import Path
import re
import subprocess
import tempfile

LANE = re.compile(r'DSD zero-spill lane: (\S+) ([a-z]+(?: [a-z]+)?) \(|DSD zero-spill lane: (input) (source)')

# (name, args after the input, expected "effect class" strings)
PCM = ['-t', 'raw', '-e', 'signed', '-b', '32', 'OUT']
ROUTES = [
    ('rate48', PCM + ['rate', '48000'], ['dsdpcm source', 'rate native', 'output sink']),
    ('dsdpcm44', PCM + ['dsdpcm', '44100'], ['dsdpcm source', 'output sink']),
    ('dsdpcm-fx', PCM + ['dsdpcm', '48000', 'highpass', '20', 'sinc', '30-20k'],
     ['dsdpcm source', 'highpass double settle', 'sinc double reach']),
    ('gain-norm', PCM + ['gain', '-3', 'norm', '-1'], ['gain double', 'norm double']),
    ('biquads', PCM + ['highpass', '20', 'equalizer', '1000', '1q', '3', 'bass', '+2'],
     ['highpass double settle', 'equalizer double settle', 'bass double settle']),
    ('fir', PCM + ['sinc', '30-20k', 'hilbert'], ['sinc double reach', 'hilbert double reach']),
    ('delays', PCM + ['echo', '0.8', '0.88', '60', '0.4', 'chorus', '0.7', '0.9', '55', '0.4', '0.25', '2', '-t'],
     ['echo double delay', 'chorus double delay']),
    ('mixing', PCM + ['remix', '1v0.7,2v0.3', '2v0.7,1v0.3', 'swap', 'stats'], ['remix shadow', 'swap shadow', 'stats pass']),
    ('recursive', PCM + ['compand', '0.02,0.2', '-60,-60,-30,-20,0,-10', '-3', '-90', '0.05', 'reverb', 'phaser'],
     ['compand shadow settle', 'reverb shadow settle', 'phaser double settle']),
    ('index', PCM + ['trim', '0.005', 'pad', '0.002', '0.002', 'fade', '0.003', '0', '0.003', 'reverse'],
     ['trim double', 'pad double', 'fade double', 'reverse double']),
    ('hp-rate', PCM + ['highpass', '20', 'rate', '44100', 'overdrive', '3'],
     ['highpass double settle', 'rate native', 'overdrive double settle']),
    ('dither16', ['-t', 'raw', '-e', 'signed', '-b', '16', 'OUT', 'rate', '48000', 'dither'],
     ['rate native', 'dither double']),
    ('to-dsd-gain', ['-r', 'dsd64', 'OUT.dsf', 'gain', '-1', 'highpass', '20'],
     ['gain double', 'highpass double settle', 'pcmdsd encoder']),
    ('flanger', PCM + ['flanger'], ['flanger shadow reach']),
    ('flanger-feedback', PCM + ['flanger', '1', '2', '50'], ['flanger shadow settle']),
    ('mcompand-one', PCM + ['mcompand', '0.005,0.01 -60,-60,-30,-20,0,-10'], ['mcompand shadow settle']),
    ('centercut', PCM + ['centercut', '-w', '256'], ['centercut shadow reach']),
    ('tremolo', PCM + ['tremolo', '7', '60'], ['tremolo shadow']),
    ('gain-en', PCM + ['gain', '-en', '-1'], ['gain double']),
    ('gain-enh', PCM + ['gain', '-en', '-h', '-3', 'rate', '48000'], ['gain double', 'rate native']),
    ('delay-to-dsd', ['-r', 'dsd64', 'OUT.dsf', 'delay', '0.01', '0.01'], ['delay shadow', 'pcmdsd encoder']),
    ('dither-rate', ['-t', 'raw', '-e', 'signed', '-b', '16', 'OUT', 'dither', 'rate', '48000'],
     ['dither double', 'rate native']),
]
# mono source (N = 1): source, rate and encoder take one flow
MONO_ROUTES = [
    ('mono-rate', PCM + ['rate', '44100'], ['dsdpcm source', 'rate native']),
    ('mono-hp-dsd', ['-r', 'dsd64', 'OUT.dsf', 'highpass', '20'], ['highpass double settle', 'pcmdsd encoder']),
    ('mono-vol-rate', ['-v', '0.5', 'SRC'] + PCM + ['rate', '48000'], ['input source', 'rate native']),
]
# per-input decodes: the input combiner is the lane source
INPUT_ROUTES = [
    ('vol-rate', ['-v', '0.5', 'SRC'] + PCM + ['rate', '48000'], ['input source', 'rate native']),
    ('mix-rate', ['-m', 'SRC', 'SRC'] + PCM + ['rate', '44100'], ['input source', 'rate native']),
]
# deferred to 2.0.1 (OI-W2-04): must report "unpaired"
DEFERRED = [
    ('silence', ['silence', '1', '0.001', '1%']),
    ('tempo', ['tempo', '1.1']),
    ('flanger-unbounded', ['flanger', '1', '2', '100']),
    ('dither-s', ['rate', '44100', 'dither', '-s']),
]
BUFFERS = ('997', '8192', '65536')


def clean_env():
    env = {k: v for k, v in os.environ.items()
           if not re.match(r'^(SOX_|LSX_|OMP_|GOMP_|P73_|ZS_)', k)}
    env.update(LC_ALL='C', OMP_NUM_THREADS='1')
    return env


def run(sox, args, env, buffer=None):
    argv = [sox, '-R', '-V4', '--dsd-layout-loss', 'warn'] + (['--buffer', buffer] if buffer else []) + args
    return subprocess.run(argv, env=env, capture_output=True)


def classes(stderr):
    text = stderr.decode(errors='replace')
    found = set()
    for m in LANE.finditer(text):
        if m.group(1): found.add(f'{m.group(1)} {m.group(2)}')
        else: found.add(f'{m.group(3)} {m.group(4)}')
    return text, found


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--sox', type=Path, required=True)
    p.add_argument('--scratch', type=Path, default=None)
    p.add_argument('--seconds', default='0.25')
    a = p.parse_args()
    sox = str(a.sox.resolve())
    env = clean_env()
    failures, checked = [], 0
    with tempfile.TemporaryDirectory(prefix='zs-lane-', dir=a.scratch) as tmp:
        root = Path(tmp)
        wav = root / 'source.wav'
        subprocess.run([sox, '-R', '-n', '-r', '88200', '-c', '2', '-b', '24', str(wav), 'synth',
                        a.seconds, 'sine', '997', 'sine', '1499', 'vol', '0.4'],
                       env=env, check=True, capture_output=True)
        src = root / 'source.dsd64.dsf'
        subprocess.run([sox, '-R', str(wav), '-r', 'dsd64', str(src)], env=env, check=True, capture_output=True)
        mwav, mono = root / 'mono.wav', root / 'mono.dsd64.dsf'
        subprocess.run([sox, '-R', '-n', '-r', '88200', '-c', '1', '-b', '24', str(mwav), 'synth',
                        a.seconds, 'sine', '997', 'vol', '0.4'], env=env, check=True, capture_output=True)
        subprocess.run([sox, '-R', str(mwav), '-r', 'dsd64', str(mono)], env=env, check=True, capture_output=True)

        def route(name, args, expect, place_src, src=src):
            nonlocal checked
            digests = {}
            suffix = '.dsf' if 'OUT.dsf' in args else '.raw'
            for buf in BUFFERS:
                out = root / f'{name}.{buf}{suffix}'
                argv = [str(src) if x == 'SRC' else str(out) if x in ('OUT', 'OUT.dsf') else x
                        for x in args]
                if place_src: argv = [str(src)] + argv
                r = run(sox, argv, env, buf)
                text, found = classes(r.stderr)
                if r.returncode:
                    failures.append(f'{name} --buffer {buf}: exit {r.returncode}: {text.strip().splitlines()[-1:]}')
                    return
                if 'DSD zero-spill lane: open' not in text:
                    failures.append(f'{name}: lane not opened')
                missing = [e for e in expect if e not in found]
                if missing:
                    failures.append(f'{name}: missing lane classes {missing}; found {sorted(found)}')
                unpaired = sorted(f for f in found if f.endswith(' unpaired'))
                if unpaired:
                    failures.append(f'{name}: unexpected unpaired effects {unpaired}')
                digests[buf] = hashlib.sha256(out.read_bytes()).hexdigest()
                checked += 1
            if len(set(digests.values())) != 1:
                failures.append(f'{name}: output depends on --buffer {digests}')

        for name, args, expect in ROUTES:
            route(name, args, expect, True)
        for name, args, expect in INPUT_ROUTES:
            route(name, args, expect, False)
        for name, args, expect in MONO_ROUTES:
            route(name, args, expect, 'SRC' not in args, mono)
        for name, fx in DEFERRED:
            out = root / f'{name}.raw'
            fmt = PCM if name != 'dither-s' else ['-t', 'raw', '-e', 'signed', '-b', '16', 'OUT']
            r = run(sox, [str(src)] + [str(out) if x == 'OUT' else x for x in fmt] + fx, env)
            text, found = classes(r.stderr)
            checked += 1
            if r.returncode:
                failures.append(f'{name}: exit {r.returncode}: {text.strip().splitlines()[-1:]}')
            elif not any(f.endswith(' unpaired') for f in found):
                failures.append(f'{name}: deferred effect does not report unpaired; found {sorted(found)}')
    for f in failures:
        print('FAIL', f)
    print(f'{"FAIL" if failures else "PASS"}: {checked} lane runs, {len(failures)} failures')
    return 1 if failures else 0


if __name__ == '__main__':
    raise SystemExit(main())
