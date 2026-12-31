#!/usr/bin/env python3
"""P07 public-rate regression outside the literal FIR edge reach.

Expected raw-PCM hashes were recorded with the *P06-plus-hotfix* binary before
P07 changes, using the exact same inputs/arguments; no P07 SRC code or P07
output was used to derive them. The 2.0.0 boundary continuation may change
edge samples; all remaining words must equal the frozen control.
"""
from __future__ import annotations
import argparse
import hashlib
import json
import math
import re
import wave
from fractions import Fraction
import os
from pathlib import Path
import subprocess
import tempfile

import p07_long_control as long_case

ROOT = Path(__file__).resolve().parents[2]

FIR = re.compile(r'rate: fir_len=(\d+) (?:dft_length=\d+ Fp=\S+ Fs=\S+ Fn=\S+ att=\S+ (\d+)/(\d+)|phases=\d+ coef_interp=\d+ size=\S+)')
GEOMETRY = re.compile(r'rate:\s+(\d+)\|\s*(\d+)\s+preload=(\d+) remL=(\d+)')


def edge_zone(log, in_hz, out_hz, options):
    """Compose literal linear-phase support in input-frame units.

    rate.c initializes halfbands, pre-DFT, arbitrary polyphase, and
    post-DFT in that order. The leading halfbands decimate by two.
    A DFT's length is its tap count at L times the stage input clock
    (not its FFT extent). Polyphase taps are at the stage input clock;
    use the larger side of their actual preload and span, plus one
    input frame for a fractional phase. The LPC extension is outside
    the input interval, not a changed interval of real samples.
    """
    if options not in ([], ['-v', '-B', '95', '-R', '180']):
        raise AssertionError('unqualified public rate options')
    filters = [(int(n), int(l) if l else None, int(m) if m else None)
               for n, l, m in FIR.findall(log)]
    geometry = [tuple(map(int, g)) for g in GEOMETRY.findall(log)]
    shifts = len(geometry) - len(filters)
    if not filters or shifts < 0 or sum(l is None for _, l, _ in filters) > 1:
        raise AssertionError('unrecognized public rate stage geometry')
    ratio = Fraction(out_hz, in_hz)
    current = Fraction(1)
    support = Fraction(0)
    for before, after, preload, rem in geometry[:shifts]:
        if not before or before != after or preload != before or rem:
            raise AssertionError('unrecognized halfband geometry')
        support += Fraction(before + 1) / current
        current /= 2
    dft_ratio = math.prod(Fraction(l, m) for _, l, m in filters if l is not None)
    arb_ratio = ratio / (current * dft_ratio)
    for (taps, l, m), (before, after, preload, rem) in zip(filters, geometry[shifts:]):
        if l is not None:
            peak = preload*l + rem
            if before or after or peak != (taps-1)//2 or not 0 <= rem < l:
                raise AssertionError('unrecognized linear-phase DFT geometry')
            extent = Fraction(max(peak, taps-1-peak)+l, l)
            factor = Fraction(l, m)
        else:
            if before or after < taps-1 or preload != (taps-1)//2 or rem:
                raise AssertionError('unrecognized polyphase geometry')
            extent = max(preload, after-preload) + 1
            factor = arb_ratio
        support += Fraction(extent) / current
        current *= factor
    if current != ratio:
        raise AssertionError('public rate stage clock mismatch')
    return math.ceil(support*ratio)


def long_public_rate(args,td):
    """OI-TST-13. UNRUN until the owner supplies the control."""
    case=json.loads(long_case.MANIFEST.read_text())['case']
    raw=args.long_control/f"{case['name']}.s32le.raw"
    record=args.long_control/f"{case['name']}.json"
    if not raw.is_file() or not record.is_file():
        print(f"UNRUN {case['name']}: owner control missing: {raw}")
        return False
    record=json.loads(record.read_text())
    control=raw.read_bytes()
    if (record['name']!=case['name'] or record['input_pcm_sha256']!=case['input_pcm_sha256'] or
            not record['reproduces_nine_controls'] or len(control)!=case['pcm_bytes'] or
            hashlib.sha256(control).hexdigest()!=record['control_sha256']):
        raise AssertionError(f"invalid control: {case['name']}")
    source,output=td/'long.wav',td/'long.raw'
    long_case.write_input(source,case)
    cmd=long_case.command(args.sox.resolve(),source,output,case)
    cp=subprocess.run([cmd[0],'-V4',*cmd[1:]],capture_output=True,text=True,timeout=45,
                      env={**os.environ,'OMP_NUM_THREADS':'1'})
    if cp.returncode:
        raise AssertionError(f"public rate failed: {case['name']}: {cp.stderr[-250:]}")
    candidate=output.read_bytes()
    frames=len(control)//4
    edge=edge_zone(cp.stderr,case['input_hz'],case['output_hz'],case['public_rate_options'])
    interior=frames-2*edge
    if len(candidate)!=len(control) or interior<4000:
        raise AssertionError(f"invalid extent: {case['name']} frames={len(candidate)//4} edge={edge}")
    if control[4*edge:4*(frames-edge)]!=candidate[4*edge:4*(frames-edge)]:
        raise AssertionError(f"public rate changed outside edge: {case['name']} compared={interior}")
    print(f"PASS {case['name']}: compared={interior} frames, edge={edge}, total={frames}")
    return True


def main():
    p=argparse.ArgumentParser()
    p.add_argument('--sox',type=Path,required=True)
    p.add_argument('--goldens',type=Path,default=ROOT/'tests/dsd/results/P07/numeric/public-rate-goldens.json')
    p.add_argument('--long-control',type=Path,default=long_case.CONTROL)
    args=p.parse_args()
    if not args.goldens.is_file():
        print(f"UNRUN required P07 public rate: frozen P06-plus-hotfix manifest missing: {args.goldens}")
        return 2
    manifest=json.loads(args.goldens.read_text())
    if not manifest.get('all_equivalent') or len(manifest['cases'])!=9:
        raise AssertionError('missing/unqualified P06-plus-hotfix public-rate goldens')
    compared = uncovered = 0
    with tempfile.TemporaryDirectory(prefix='p07-rate-regression-') as td:
        for case in manifest['cases']:
            output=Path(td)/'output.raw'
            source=ROOT/'tests/dsd/fixtures'/case['input']
            with wave.open(str(source),'rb') as wav:
                if wav.getnchannels()!=1:
                    raise AssertionError('unexpected P07 fixture channel count')
                in_hz=wav.getframerate()
            cmd=[str(args.sox.resolve()),'-V4','-D',str(source),
                 '-t','raw','-L','-e','signed-integer','-b','32',str(output),
                 'rate',*case['public_rate_options'],str(case['output_hz'])]
            cp=subprocess.run(cmd,capture_output=True,text=True,timeout=45,
                              env={**os.environ,'OMP_NUM_THREADS':'1'})
            if cp.returncode:
                raise AssertionError(f"public rate failed: {case['name']}: {cp.stderr[-250:]}")
            control=(args.goldens.parent/'control-raw'/f"{case['name']}.s32le.raw").read_bytes()
            candidate=output.read_bytes()
            if (len(control)!=case['pcm_bytes'] or len(candidate)!=len(control) or
                    len(control)%4 or hashlib.sha256(control).hexdigest()!=case['control_sha256']):
                raise AssertionError(f"invalid control or output extent: {case['name']}")
            frames=len(control)//4
            edge=edge_zone(cp.stderr,in_hz,case['output_hz'],case['public_rate_options'])
            interior=max(0,frames-2*edge)
            if not interior:
                print(f"UNRUN {case['name']}: compared=0 frames, edge={edge}, total={frames}; owner decision")
                uncovered+=1
                continue
            if control[4*edge:4*(frames-edge)]!=candidate[4*edge:4*(frames-edge)]:
                raise AssertionError(f"public rate changed outside edge: {case['name']} compared={interior}")
            print(f"PASS {case['name']}: compared={interior} frames, edge={edge}, total={frames}")
            compared+=1
        if long_public_rate(args,Path(td)): compared+=1
        else: uncovered+=1
    print(f'P07 public rate: {compared} PASS, {uncovered} UNRUN')
    return 0
if __name__=='__main__':raise SystemExit(main())
