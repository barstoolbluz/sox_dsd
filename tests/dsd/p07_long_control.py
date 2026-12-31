#!/usr/bin/env python3
"""OI-TST-13: input and control of the long 705to48_high public rate case.

    p07_long_control.py --sox UPSTREAM_SOX [--output DIR]

UPSTREAM_SOX is the sox_ng 14.8.0.1 build that made the nine existing
public-rate controls. The script first repeats those nine cases with it and
stops unless every output has the recorded control SHA-256. Only then does it
convert the long input and write DIR/705to48_high_long.s32le.raw and
DIR/705to48_high_long.json (default DIR: tests/dsd/results/P07/numeric/
control-raw-long). test_p07_public_rate.py reads both files from there; the
case is UNRUN until they exist."""
import argparse, hashlib, json, os, pathlib, struct, subprocess, sys, tempfile, wave

ROOT = pathlib.Path(__file__).resolve().parents[2]
NUMERIC = ROOT / 'tests/dsd/results/P07/numeric'
MANIFEST = NUMERIC / 'public-rate-long.json'
CONTROL = NUMERIC / 'control-raw-long'


def write_input(path, case):
    """Bounded 16-bit noise from a 32-bit xorshift; integers only."""
    x, data = case['seed'], bytearray()
    for _ in range(case['input_frames']):
        x ^= x << 13 & 0xffffffff
        x ^= x >> 17
        x ^= x << 5 & 0xffffffff
        data += struct.pack('<h', (x >> 18) - 8192)
    if hashlib.sha256(data).hexdigest() != case['input_pcm_sha256']:
        raise SystemExit('long case: generated input differs from the manifest')
    with wave.open(str(path), 'wb') as w:
        w.setparams((1, 2, case['input_hz'], 0, 'NONE', ''))
        w.writeframes(data)


def command(sox, source, output, case):
    """The comparator's command, without its log level."""
    return [str(sox), '-D', str(source), '-t', 'raw', '-L', '-e', 'signed-integer', '-b', '32',
            str(output), 'rate', *case['public_rate_options'], str(case['output_hz'])]


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--sox', type=pathlib.Path, required=True)
    p.add_argument('--output', type=pathlib.Path, default=CONTROL)
    a = p.parse_args()
    sox = a.sox.resolve()
    env = {**os.environ, 'OMP_NUM_THREADS': '1'}
    with tempfile.TemporaryDirectory() as td:
        out = pathlib.Path(td) / 'out.raw'

        def convert(source, case):
            subprocess.run(command(sox, source, out, case), check=True, env=env)
            return out.read_bytes()
        bad = 0
        for case in json.loads((NUMERIC / 'public-rate-goldens.json').read_text())['cases']:
            same = hashlib.sha256(convert(ROOT / 'tests/dsd/fixtures' / case['input'], case)).hexdigest() == case['control_sha256']
            print('same     ' if same else 'DIFFERENT', case['name'])
            bad += not same
        if bad:
            print(f'STOP: this build does not reproduce {bad} of the nine existing controls; no control written')
            return 1
        case = json.loads(MANIFEST.read_text())['case']
        source = pathlib.Path(td) / 'in.wav'
        write_input(source, case)
        control = convert(source, case)
    if len(control) != case['pcm_bytes']:
        raise SystemExit(f'long case: {len(control)} bytes, expected {case["pcm_bytes"]}')
    version = subprocess.run([str(sox), '--version'], capture_output=True, text=True).stdout.strip()
    a.output.mkdir(parents=True, exist_ok=True)
    (a.output / f"{case['name']}.s32le.raw").write_bytes(control)
    (a.output / f"{case['name']}.json").write_text(json.dumps({
        'schema': 'sox.dsd.p07.public-rate-long-control.v1', 'name': case['name'],
        'control_sha256': hashlib.sha256(control).hexdigest(),
        'input_pcm_sha256': case['input_pcm_sha256'], 'control_build': version.replace(str(a.sox), 'sox'),
        'control_binary_sha256': hashlib.sha256(sox.read_bytes()).hexdigest(),
        'reproduces_nine_controls': True}, indent=2) + '\n')
    print(f"wrote {a.output}/{case['name']}.s32le.raw {hashlib.sha256(control).hexdigest()}")
    return 0


if __name__ == '__main__':
    sys.exit(main())
