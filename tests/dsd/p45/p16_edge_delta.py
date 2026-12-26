#!/usr/bin/env python3
"""Untimed, scoped P16 synthetic audit; never a historical receipt replacement.

Compare the exact P16 short stereo fixture chronology for 12 scalar cases.
P16 here is the October packed-reader integration suite, not the restricted
December R7 owner return. No December P16 fields are read.
"""
import argparse
import hashlib
import math
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from test_edge_extended import read_bits

RATES = (2822400, 5644800, 11289600)
FRAMES = 32776
OUTPUT = 44100
MASK = (1 << 64) - 1


def sha(data):
    return hashlib.sha256(data).hexdigest()


def expected_bits(channel):
    result = bytearray(FRAMES // 8)
    for j in range(FRAMES):
        v = ((j * 0x9e3779b97f4a7c15) ^ ((channel + 1) * 0xbf58476d1ce4e5b9)) & MASK
        v = ((v ^ (v >> 30)) * 0xbf58476d1ce4e5b9) & MASK
        v = ((v ^ (v >> 27)) * 0x94d049bb133111eb) & MASK
        result[j // 8] |= ((v ^ (v >> 31)) & 1) << (j % 8)
    return bytes(result)


def run(sox, src, profile, packed):
    env = {k: v for k, v in os.environ.items()
           if not k.startswith(('SOX_', 'LSX_', 'OMP_', 'GOMP_', 'KMP_'))}
    env.update(SOX_OPTS='', OMP_NUM_THREADS='1', LC_ALL='C',
               SOX_DSD_KERNEL_FIR='scalar')
    if packed:
        env['SOX_DSD_PACKED_INPUT'] = '1'
    command = [str(sox), '-V4', '--dsd-mode', 'auto', '--combine=merge',
               '--dsd-layout-loss', 'warn', '--decode', profile, '-D',
               str(src), '-r', str(OUTPUT), '-t', 'raw', '-e',
               'signed-integer', '-b', '32', '-']
    cp = subprocess.run(command, env=env, stdin=subprocess.DEVNULL,
                        capture_output=True, check=True, timeout=90)
    assert (b'P16: native packed input enabled' in cp.stderr) == packed
    assert cp.stdout and len(cp.stdout) % 8 == 0
    return cp.stdout


def metrics(old, new):
    assert len(old) == len(new) and len(old) % 8 == 0
    count = len(old) // 8
    changes = []
    for i, (a, b) in enumerate(zip(struct.iter_unpack('<ii', old),
                                   struct.iter_unpack('<ii', new))):
        d = max(abs(x - y) for x, y in zip(a, b))
        if d:
            changes.append((i, d))
    # Edge-distance classification is descriptive, not an acceptance limit.
    def interior(ms):
        n = math.ceil(OUTPUT * ms / 1000)
        if count <= 2*n:
            return 'NO_INTERIOR'
        return str(max((d for i, d in changes if n <= i < count-n), default=0))
    peak = max((d for _, d in changes), default=0)
    return (count, len(changes), changes[0][0] if changes else '-',
            changes[-1][0] if changes else '-', peak,
            20*math.log10(peak/2**31) if peak else '-inf',
            interior(5), interior(10))


def main():
    p = argparse.ArgumentParser(description=__doc__)
    for name in ('old', 'candidate', 'unit'):
        p.add_argument('--'+name, required=True, type=lambda v: Path(v).resolve())
    a = p.parse_args()
    ref = tuple(expected_bits(c) for c in range(2))
    for name in ('old', 'candidate', 'unit'):
        binary = getattr(a, name)
        print('binary', name, sha(binary.read_bytes()), flush=True)
    print('fixture\tfixture_sha256\trate\tprofile\tframes\tchanged_frames\t'
          'first_changed_frame\tlast_changed_frame\tpeak_delta_lsb\t'
          'peak_delta_dbfs\tinterior5ms_delta_lsb\tinterior10ms_delta_lsb\t'
          'old_sha256\tnew_sha256\told_packed_equal\tnew_packed_equal', flush=True)
    with tempfile.TemporaryDirectory() as tmp:
        d = Path(tmp)
        subprocess.run([str(a.unit), 'fixtures', tmp], check=True,
                       capture_output=True, timeout=120)
        for rate in RATES:
            outputs = {}
            for ext in ('dsf', 'dff'):
                src = d / f'p16-2-{rate}.{ext}'
                assert read_bits(src, rate) == ref, 'fixture chronology mismatch'
                for profile in ('mastering', 'wideband'):
                    old = run(a.old, src, profile, False)
                    new = run(a.candidate, src, profile, False)
                    assert run(a.old, src, profile, True) == old
                    assert run(a.candidate, src, profile, True) == new
                    if ext == 'dsf':
                        outputs[profile] = old, new
                    else:
                        assert (old, new) == outputs[profile], 'container mismatch'
                    print(src.name, sha(src.read_bytes()), rate, profile,
                          *metrics(old, new), sha(old), sha(new), 'YES', 'YES',
                          sep='\t', flush=True)
    print('PASS 12 synthetic cases: fixture chronology, containers, packed/expanded; numerical deltas unadjudicated')


if __name__ == '__main__':
    main()
