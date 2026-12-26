#!/usr/bin/env python3
"""Current P15 fixture/alias comparison, not a rebaseline of P15 receipts."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import wave

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from reference import fixtures
from p16_edge_delta import metrics, sha, RATES, OUTPUT


def main():
    p = argparse.ArgumentParser(description=__doc__)
    for name in ('old', 'candidate'):
        p.add_argument('--'+name, required=True, type=lambda x: Path(x).resolve())
    a = p.parse_args()
    env = {k: v for k, v in os.environ.items()
           if not k.startswith(('SOX_', 'LSX_', 'OMP_', 'GOMP_', 'KMP_'))}
    env.update(SOX_OPTS='', OMP_NUM_THREADS='1', LC_ALL='C',
               SOX_DSD_KERNEL_FIR='scalar')
    for name in ('old', 'candidate'):
        print('binary', name, sha(getattr(a, name).read_bytes()))
    print('fixture\tfixture_sha256\tprofile\told_current_id\tnew_current_id\t'
          'old_wav_sha256\tnew_wav_sha256\tframes\tchanged_frames\tfirst\tlast\t'
          'peak_delta_lsb\tpeak_delta_dbfs\tinterior5ms_lsb\tinterior10ms_lsb')
    with tempfile.TemporaryDirectory() as tmp:
        t = Path(tmp)
        for rate in RATES:
            src = t / f'dsd{rate//44100}.dsf'
            src.write_bytes(fixtures.make_dsf(fixtures.bits(65536, 2), rate))
            for profile in ('mastering', 'wideband'):
                versions = []
                for b in (a.old, a.candidate):
                    human = profile  # Current registry no longer accepts the historical conservative alias.
                    expected = f'decode.{profile}.dsd{rate//44100}'
                    args = ['-D', str(src), '-r', str(OUTPUT), '-e',
                            'signed-integer', '-b', '32']
                    plan = subprocess.run([str(b), '--plan', '--decode', human,
                                           *args, str(t/'plan.wav')], env=env,
                                          capture_output=True, check=True, timeout=55)
                    ident = json.loads(plan.stdout)['decoder']['id']
                    assert ident == expected and not (t/'plan.wav').exists()
                    wavs = []
                    for selector in (ident, human):
                        out = t/'audio.wav'
                        subprocess.run([str(b), '--decode', selector, '--dsd-mode',
                                        'auto', *args, str(out)], env=env,
                                       capture_output=True, check=True, timeout=55)
                        wavs.append(out.read_bytes())
                        with wave.open(str(out), 'rb') as f:
                            assert f.getframerate() == OUTPUT and f.getnchannels() == 2
                            assert f.getsampwidth() == 4 and f.getnframes() > 0
                            payload = f.readframes(f.getnframes())
                            assert len(payload) == f.getnframes()*8
                        out.unlink()
                    assert wavs[0] == wavs[1], 'current pinned alias differs'
                    versions.append((ident, sha(wavs[0]), payload))
                old, new = versions
                print(src.name, sha(src.read_bytes()), profile, old[0], new[0],
                      old[1], new[1], *metrics(old[2], new[2]), sep='\t', flush=True)
    print('PASS 6 current alias cases; historical output pins remain unchanged')


if __name__ == '__main__':
    main()
