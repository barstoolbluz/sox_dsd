#!/usr/bin/env python3
"""File-level acceptance for the lut reconstruction FIR tier.

Fixtures are authored from known bit chronology, not by the encoder. Checks:
  * the report's composite hash matches src/dsd_coeffs_lut.h
  * automatic selection reports lut at DSD64/DSD128 and not at DSD256
  * lut and scalar decodes agree to one int32 LSB at DSD64 and DSD128
  * DSF (LSB and MSB storage) and DSDIFF carriers of the same bits decode to
    identical bytes under lut
  * the packed input adapter and the expanded path give identical bytes
  * a forced lut plan is executable
Run from any directory with --sox <built binary>.
"""
from __future__ import annotations

from pathlib import Path as _DSDPath
import sys as _DSDSys
_DSD = _DSDPath(__file__).resolve().parents[1]
_DSDSys.path[:0] = [str(_DSD / _part) for _part in
                    ('support', 'phases', 'generators', 'qualification',
                     'benchmarks', 'checks')] + [str(_DSD)]

import argparse
import array
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile

from reference import fixtures

ROOT = Path(__file__).resolve().parents[3]
DSD64, DSD128, DSD256 = 2822400, 5644800, 11289600


def run(sox, *args, env=None):
    e = dict(os.environ)
    e.pop('SOX_DSD_KERNEL_FIR', None)
    e.pop('SOX_DSD_PACKED_INPUT', None)
    if env:
        e.update(env)
    return subprocess.run([str(sox), *map(str, args)], env=e,
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)


def require(cond, message):
    if not cond:
        raise SystemExit('FAIL: ' + message)


def decode_s32(sox, src, dst, tier=None, extra=()):
    env = {'SOX_DSD_KERNEL_FIR': tier} if tier else None
    p = run(sox, '-D', '--dsd-layout-loss', 'warn', *extra, src, '-t', 's32', dst, env=env)
    require(p.returncode == 0, f'decode {src} ({tier}) failed: {p.stderr[-600:]}')
    return array.array('i', Path(dst).read_bytes())


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--sox', required=True)
    args = ap.parse_args()
    sox = Path(args.sox)
    summary = []

    header = (ROOT / 'src' / 'dsd_coeffs_lut.h').read_text()
    macro = re.search(r'LSX_DSD_LUT_COMPOSITE_SHA256 "([0-9a-f]{64})"', header).group(1)
    require(macro in (ROOT / 'src' / 'dsd_stats.c').read_text(),
            'dsd_stats.c composite hash differs from dsd_coeffs_lut.h')

    with tempfile.TemporaryDirectory() as tmp:
        d = Path(tmp)
        files = {}
        for rate, seconds in ((DSD64, 1.0), (DSD128, 0.5), (DSD256, 0.125)):
            # DSDIFF stores whole bytes, so the shared carrier timeline is
            # byte-aligned; a separate DSF ends mid-byte.
            frames = int(rate * seconds) // 8 * 8
            timeline = fixtures.bits(frames + 13, 2, 'random')
            aligned = tuple(t[:frames] for t in timeline)
            tag = rate // 44100
            files[(tag, 'odd')] = d / f'dsd{tag}-odd.dsf'
            files[(tag, 'odd')].write_bytes(fixtures.make_dsf(timeline, rate))
            files[(tag, 'dsf')] = d / f'dsd{tag}.dsf'
            files[(tag, 'dsf')].write_bytes(fixtures.make_dsf(aligned, rate))
            if rate != DSD256:
                files[(tag, 'msb')] = d / f'dsd{tag}-msb.dsf'
                files[(tag, 'msb')].write_bytes(fixtures.make_dsf(aligned, rate, bps=8))
                files[(tag, 'dff')] = d / f'dsd{tag}.dff'
                files[(tag, 'dff')].write_bytes(fixtures.make_dff(aligned, rate))

        for tag, expect in ((64, True), (128, True), (256, False)):
            rep = d / f'r{tag}.json'
            p = run(sox, '--report', rep, '-D', files[(tag, 'dsf')], '-b', '24', d / f'o{tag}.wav')
            require(p.returncode == 0, p.stderr[-600:])
            dec = json.loads(rep.read_text())['processing']['decoder'][0]
            is_lut = dec['fir_kernel_actual'] == 'lut'
            require(is_lut == expect, f'DSD{tag} automatic tier {dec["fir_kernel_actual"]}')
            require(('bank_lut_composite_sha256' in dec['coefficients']) == is_lut,
                    f'DSD{tag} composite hash presence')
            if is_lut:
                require(dec['coefficients']['bank_lut_composite_sha256'] == macro,
                        'reported composite hash')
        summary.append('auto=lut at DSD64/DSD128 only')

        for tag in (64, 128):
            outs = {}
            for kind in ('dsf', 'msb', 'dff'):
                outs[kind] = decode_s32(sox, files[(tag, kind)], d / f'{kind}.raw', 'lut')
            require(outs['dsf'] == outs['msb'] == outs['dff'], f'DSD{tag} container parity')
            for kind in ('dsf', 'odd'):
                ref = decode_s32(sox, files[(tag, kind)], d / 's.raw', 'scalar')
                a = decode_s32(sox, files[(tag, kind)], d / 'l.raw', 'lut')
                require(len(a) == len(ref), f'DSD{tag} {kind} frame count')
                diffs = [abs(x - y) for x, y in zip(a, ref) if x != y]
                require(not diffs or max(diffs) <= 1, f'DSD{tag} lut vs scalar exceeds one LSB')
                summary.append(f'DSD{tag} {kind}: {len(diffs)} of {len(a)} int32 samples differ, '
                               f'max {max(diffs, default=0)} LSB')

            mix = []
            for packed in ('0', '1'):
                out = d / f'mix{packed}.raw'
                p = run(sox, '-D', '--dsd-layout-loss', 'warn', '-m', files[(tag, 'dsf')],
                        files[(tag, 'dff')], '-t', 's32', out,
                        env={'SOX_DSD_PACKED_INPUT': packed})
                require(p.returncode == 0, p.stderr[-600:])
                mix.append(out.read_bytes())
            require(mix[0] == mix[1], f'DSD{tag} packed adapter parity')
        summary.append('packed adapter == expanded path')

        p = run(sox, '--plan', files[(64, 'dsf')], d / 'plan.wav', env={'SOX_DSD_KERNEL_FIR': 'lut'})
        require(p.returncode == 0 and json.loads(p.stdout).get('executable') is True,
                'forced lut plan not executable')
    print('lut CLI PASS: ' + '; '.join(summary))
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
