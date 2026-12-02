#!/usr/bin/env python3
"""Verify selection, explicit ID, both precision routes and channel isolation."""
import argparse
import json
import math
import os
from pathlib import Path
import struct
import subprocess
import tempfile
import wave

from test_cli_usability import payload_dsf


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--sox', type=Path, required=True)
    args = parser.parse_args()
    exe = args.sox.resolve()
    profile = 'encode.sdm10.v1.dsd64'
    candidate = '1b9154348dda83760c843df7a904b64f4b2f2c2a34e27343d88574f879da9641'
    with tempfile.TemporaryDirectory(prefix='sox-sdm10-') as tmp:
        d = Path(tmp)
        n = 2051
        for name, channels in [('st', (997, 1531)), ('left', (997,)), ('right', (1531,)), ('hot', (11025, 1531))]:
            with wave.open(str(d / (name + '.wav')), 'wb') as f:
                f.setparams((len(channels), 2, 44100, n, 'NONE', 'not compressed'))
                def sample(i, freq):
                    if name == 'hot' and freq == 11025:
                        phase = .6
                        gain = .99/max(abs(math.sin(math.pi*j/2+phase)) for j in range(4))
                        return round(32767*gain*math.sin(math.pi*i/2+phase))
                    return round(10000*math.sin(i*2*math.pi*freq/44100))
                f.writeframes(b''.join(struct.pack('<h', sample(i, freq))
                                       for i in range(n) for freq in channels))

        def run(*opts, ok=True):
            p = subprocess.run([str(exe), *map(str, opts)], capture_output=True, text=True, timeout=120,
                               env={**os.environ, 'OMP_NUM_THREADS': '2', 'OMP_DYNAMIC': 'FALSE', 'OMP_PROC_BIND': 'false'})
            assert (p.returncode == 0) == ok, (opts, p.returncode, p.stderr)
            return p

        for precision in ((), ('--precision', '64')):
            flags = (*precision, '--encode', 'sdm10')
            plan = json.loads(run(*flags, '--plan', d/'st.wav', '-r', 'dsd64', d/'plan.dsf').stdout)
            enc = plan['encoder']
            assert enc['id'] == profile and enc['qualified'] is True and enc['sdm10_candidate'] == candidate, enc
            assert enc['warning_clip_ceiling'] == .5 and enc['planned_linear_gain'] == 1 and enc['modulator_input_scale'] == .5, enc
            for selector in ('sdm10', profile):
                for rate in ('dsd128', 'dsd256', 'dsd512', 'dsd1024'):
                    run(*precision, '--encode', selector, d/'st.wav', '-r', rate, d/'bad.dsf', ok=False)
                    assert not (d/'bad.dsf').exists()
            run(*flags, '--sdm12-workers', '0', d/'st.wav', '-r', 'dsd64', d/'bad.dsf', ok=False)
            outputs = []
            for name, selector, channels in [('st', 'sdm10', 2), ('st', profile, 2), ('left', 'sdm10', 1), ('right', 'sdm10', 1)]:
                dst = d/'out.dsf'; report = d/'out.json'
                run(*precision, '--encode', selector, '--report', report, d/(name+'.wav'), '-r', 'dsd64', dst)
                j = json.loads(report.read_text())
                assert j['status'] == 'complete' and int(j['output']['native_completed_frames']) == n*64, j
                rows = j['processing']['encoder']
                assert len(rows) == channels
                for row in rows:
                    assert row['profile_id'] == profile and row['qualified'] is True and row['sdm10_candidate'] == candidate, row
                    assert int(row['sdm10_guard_interventions']) == 0 and row['sdm10_status'] == 0, row
                    assert row['clip_ceiling_applied'] == .5 and row['headroom_applied_db'] == 0, row
                outputs.append(payload_dsf(dst, channels, n*64))
            assert outputs[0] == outputs[1], 'alias and exact ID differ'
            assert outputs[0][0] == outputs[2][0] and outputs[0][1] == outputs[3][0], 'channel isolation'
            # Explicit effect and multithreaded channel routing retain the same bits.
            dst = d/'effect.dsf'
            run(*precision, d/'st.wav', '-r', 'dsd64', dst, 'pcmdsd', '-p', 'sdm10', 'dsd64')
            assert payload_dsf(dst, 2, n*64) == outputs[0], 'explicit effect mismatch'
            for extra in (('--multi-threaded',), ('--headroom', '0'), ('--auto-headroom',)):
                dst = d/'extra.dsf'
                run(*flags, *extra, d/'st.wav', '-r', 'dsd64', dst)
                assert payload_dsf(dst, 2, n*64) == outputs[0], extra
            dst = d/'hot.dsf'; report = d/'hot.json'
            run(*flags, '--report', report, d/'hot.wav', '-r', 'dsd64', dst)
            rows = json.loads(report.read_text())['processing']['encoder']
            assert int(rows[0]['clipped_interpolated_samples']) > 0 and rows[0]['headroom_applied_db'] == 0, rows
            run(*flags, '--dsd-clip', 'error', d/'hot.wav', '-r', 'dsd64', d/'strict.dsf', ok=False)
            assert not (d/'strict.dsf').exists(), 'strict failure retained output'
            run(*flags, '--dsd-clip', 'error', '--auto-headroom', '--report', report, d/'hot.wav', '-r', 'dsd64', dst)
            rows = json.loads(report.read_text())['processing']['encoder']
            assert rows[0]['headroom_applied_db'] > 0 and rows[0]['headroom_applied_db'] == rows[1]['headroom_applied_db'], rows
            print('PASS SDM-10 selection, channel isolation, explicit effect, clip and headroom:', precision or 'default')


if __name__ == '__main__':
    main()
