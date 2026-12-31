#!/usr/bin/env python3
"""Source-operator witnesses for the certified v3 DSD64/128 encoder front end.

The P15 source-bound stage exporter includes the *unchanged* production
rate.c in a test executable and exposes the exact binary64 coefficients and
clock. P15's independent stage-index oracle validates those snapshot words.
This module independently evaluates short primitive and composed-stage
responses at 192, 256 and 384 bits, and compares to actual composite stage
observations. Phase 08 additionally samples the actual working-to-native 32x
SRC through the same observer and a separate 384-bit source-bound oracle.
These finite error envelopes are not universal FFT4G roundoff certificates.
"""
from __future__ import annotations

import argparse
from fractions import Fraction
import hashlib
import json
import math
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import mpmath as mp

SOURCE=Path(__file__).resolve().parents[3]
sys.path.insert(0,str(SOURCE/'tests/dsd'))
from p15_src_bound_operator import load_snapshot
from fir_reference import BANKS, sha256, window_at
from attestation import expected as accepted_manifest, digest as sha_file, REFERENCE
from immutable_reference_guard import (validate_owner_pcmdsd, baseline_bytes,
    validate_pair, owner_approvals)

PRECISIONS=(192,256,384)
FRAMES=1537
SOURCE_RATE=44100
INPUTS=(('head',0,False),('middle',FRAMES//2,False),
        ('tail',FRAMES-1,False),('composed',FRAMES//2-3,True))



FRONTEND_FROZEN_FILES = (
    'src/pcmdsd.c','src/pcmdsd.h','src/pcmdsd_coeffs.h',
    'src/pcmdsd_guards.h','src/rate.c','src/rate_internal.h',
    'src/dsd_kernels_scalar.c',
)

# W2 commit 4eb9ce3389cfb0ba5b515e6392167a754ecb1cc8 changed the
# FFT4G twiddle generator, not the source FIR design or clock. Replaying the
# sealed taps with the exact parent FFT reproduces every sealed bin; replay
# with the W2 FFT changes only these three indexed words in the 4x stage.
# Preserve byte equality for the entire snapshot after this exact transform.
_W2_FFT_BIN_TRANSITIONS = {
    975: ('0x1.f492206c20ce2p-11', '0x1.f492206c20ce1p-11'),
    5070: ('-0x1.dee7842e3af28p-51', '-0x1.dee7842e3af26p-51'),
    7219: ('0x1.54bp-53', '0x1.54ap-53'),
}
_W2_FFT_SOURCE = {
    # Owner amendment 14 (2026-12-31): the 2.0.2 identity (bit reversal swaps whole complex words).
    'src/fft4g.c': '206f04f23723d790a06c71002b514e7b2496e1f0ff99ac0ec2291354b100c047',
    'src/dsd_compat_math/legacy-trig.c': '12b2ade37fb5aec6c73dcfcad01298fe4372234fd7bf8966243bae5aaf876d11',
    'src/dsd_compat_math/legacy-trig.h': '4eaac18c458cc9fa7caf208c7bba1954fc7a0c38565fa75d6344fa8afbb295de',
    'src/dsd_compat_math/legacy-trig-i.h': 'e0a95bd7d5dc071d59ac87d62ba57b76a51c1dc9dfb665e24eab22c3f9524c93',
    'src/dsd_compat_math/legacy-table.h': '0cdd9adde27fd9d0ec1e8bb7fa40e8661a42a0f3e2e116915d1558ea19665889',
}

def _snapshot_bytes(data):
    return (json.dumps(data, separators=(',', ':')) + '\n').encode()

def expected_stage_snapshot(sealed, multiplier):
    if multiplier == 2:
        return sealed
    demand(multiplier == 4, 'unrecognized frozen stage')
    data = json.loads(sealed)
    demand(_snapshot_bytes(data) == sealed, 'noncanonical sealed stage')
    words = data['stages'][0]['fft4g_realized_bins']
    for index, (before, after) in _W2_FFT_BIN_TRANSITIONS.items():
        demand(words[index] == before, f'W2 predecessor FFT bin {index} changed')
        words[index] = after
    return _snapshot_bytes(data)

def verify_stage_snapshot(sealed, observed, multiplier):
    demand(observed == expected_stage_snapshot(sealed, multiplier),
           f'{multiplier}: production SRC coefficients or clock changed outside exact W2 FFT transition')

def stage_snapshot_controls(sealed, observed, multiplier):
    # Require exact comparison to reject changed taps, clock and any bin;
    # also reject reverting each individually approved W2 transition.
    data = json.loads(observed)
    mutations = [('tap', 'coefficients', 0, '0x1p-40'),
                 ('clock', 'L', None, data['stages'][0]['L']+1),
                 ('unapproved-bin', 'fft4g_realized_bins', 0, '0x1p-40')]
    if multiplier == 4:
        mutations += [(f'W2-revert-{i}', 'fft4g_realized_bins', i, before)
                      for i,(before,after) in _W2_FFT_BIN_TRANSITIONS.items()]
    passed = []
    for name, field, index, replacement in mutations:
        mutant = json.loads(observed)
        stage = mutant['stages'][0]
        if index is None:
            demand(stage[field] != replacement, 'ineffective clock mutation')
            stage[field] = replacement
        else:
            demand(stage[field][index] != replacement, 'ineffective word mutation')
            stage[field][index] = replacement
        try:
            verify_stage_snapshot(sealed, _snapshot_bytes(mutant), multiplier)
        except AssertionError:
            passed.append(name)
        else:
            raise AssertionError(f'{multiplier}: accepted {name} mutation')
    return passed

def verify_frozen_encoder_frontend(source):
    """Pin exactly the accepted P2 route, not the Phase 08-changed decoder.

    The untouched 286-file predecessor manifest is still the authority. Its
    full-tree guard correctly rejects the Phase 08 decoder changes and must
    not be weakened or regenerated as an implementation side effect.
    """
    owner_approvals()
    contract=accepted_manifest()
    demand(contract.get('schema')=='p08-accepted-source-independent-reference/1',
           'invalid predecessor reference schema')
    for name in FRONTEND_FROZEN_FILES:
        want=contract['source_file_sha256'].get(name)
        # Amendment 11 approves only these two exact terminal file identities;
        # owner amendment 13 (2026-12-30) replaces the src/rate.c identity for 2.0.1,
        # owner amendment 14 (2026-12-31) both identities for 2.0.2.
        if name == 'src/rate.c':
            want = '199e6b57fe15ce7a81a4411ee6612f68dba32a06e73c19d80f4bce9c53f2fb57'
        elif name == 'src/rate_internal.h':
            want = 'ef284d1130cbc9ed27d49dc71720e558a724c057f5d41a76647db5ef256ac557'
        # AM1 changes only the DSD256+ encoder rows; AM2 changes the D6
        # headroom factor. Verify the complete owner-authorized delta via D13,
        # then compare the pinned *predecessor* for the unchanged v3 rows.
        if name == 'src/pcmdsd.c':
            validate_owner_pcmdsd((source/name).read_bytes())
            observed = hashlib.sha256(baseline_bytes(name)).hexdigest()
        elif name == 'src/pcmdsd.h':
            validate_pair(name, (source/name).read_bytes())
            observed = hashlib.sha256(baseline_bytes(name)).hexdigest()
        else:
            observed = sha_file(source/name)
        demand(want and observed==want,
               f'certified encoder front end changed: {name}')
    for name,want in _W2_FFT_SOURCE.items():
        demand(sha_file(source/name)==want, f'W2 FFT source changed: {name}')
    for name,want in contract['src_stage_files'].items():
        demand(sha_file(REFERENCE/name)==want,
               f'predecessor independent SRC snapshot changed: {name}')
    return contract

def demand(ok,message):
    if not ok:raise AssertionError(message)


def invoke(argv,timeout=60):
    cp=subprocess.run([str(x) for x in argv],capture_output=True,timeout=timeout)
    demand(cp.returncode==0,f'failed {argv[:3]}: {cp.stderr[-650:]!r}')
    return cp


def unpack_f64(path:Path,n:int):
    data=path.read_bytes()
    demand(len(data)==n*8,f'{path.name}: wrong byte count')
    out=struct.unpack(f'<{n}d',data)
    demand(all(math.isfinite(v) for v in out),'nonfinite SRC/FIR observation')
    return out


def expected_length(frames,hz):
    return (frames*hz+SOURCE_RATE//2)//SOURCE_RATE


def nonzero_source(anchor,dual):
    return {anchor:0.5,**({anchor+1:-0.25,anchor+3:0.125} if dual else {})}


def exact_rational_src(stage,n,source):
    # The mapping comes from a frozen accepted-stage fixture, not the exporter
    # under test. Fraction.from_float retains every stored coefficient bit.
    return sum((Fraction.from_float(coef)*Fraction.from_float(source[j])
                for j,coef in stage.taps_to_previous(n)
                if 0<=j<FRAMES and j in source),Fraction(0))


def check_exact_reference(observed,expected,scale,where):
    with mp.workprec(384):
        reference=mp.mpf(expected.numerator)/mp.mpf(expected.denominator)
        delta=abs(observed-reference)
        maximum=mp.power(2,-155)*max(mp.mpf(1),mp.mpf(scale))
        demand(delta<=maximum,
               f'{where}: nominal 192-bit reference is low-precision or wrong phase: '
               f'{mp.nstr(delta,28)}')
    return mp.nstr(delta,48)


def oracle_src(stage,n:int,source:dict[int,float],bits:int,*,shift=0):
    # Same discrete phase schedule as the existing independent P15 operator.
    # Input zeros outside [0,FRAMES); exact stored coefficient words.
    with mp.workprec(bits):
        row=stage.taps_to_previous(n+shift)
        return mp.fsum(mp.mpf(coef)*mp.mpf(source.get(j,0.))
                       for j,coef in row if 0<=j<FRAMES and source.get(j,0.)!=0.)


def oracle_fir(stage,n:int,source:dict[int,float],bank:list[float],
               working_frames:int,bits:int,*,wrong_phase=False):
    taps=len(bank);half=taps//2
    received=n+half+1
    pos=[received-taps+j for j in range(taps)]
    if wrong_phase:pos=[k+1 for k in pos]
    with mp.workprec(bits):
        w=[oracle_src(stage,k,source,bits) if 0<=k<working_frames
           else mp.mpf(0) for k in pos]
        total=mp.mpf(bank[half])*w[half]
        for k in range(half):
            total+=mp.mpf(bank[k])*(w[k]+w[taps-1-k])
        return +total


def convergence(values,absolute_scale,where):
    # 192-bit input and coefficient words converge long before binary64.
    with mp.workprec(384):
        d1=abs(values[192]-values[256]);d2=abs(values[256]-values[384])
        allowed=(mp.power(2,-168)*max(mp.mpf(1),absolute_scale)+
                 mp.power(2,-1074))
        demand(d1<=allowed and d2<=allowed,
               f'{where}: high precision not converged: {d1} {d2}')
        return mp.nstr(d1,30),mp.nstr(d2,30)


def primitive_bound(stage,source):
    # FFT4G primitive is evaluated via convolution of captured *original*
    # exact LPF taps. A conservative N*eps*L1 estimate covers FFT butterflies,
    # plus the named P07 5e-10 independent SRC interior design criterion.
    # The latter is not a substitute for this phase/word-integrity oracle.
    taps=stage.coeff
    l1=math.fsum(abs(v) for v in taps)*stage.L
    peak=max(abs(x) for x in source.values())
    fft_est=(256*math.ceil(math.log2(stage.dft_length))*2**-53*l1*peak+
             4*math.ldexp(1.,-1074))
    return min(5e-10,max(fft_est,2e-14)),l1


def sampled_indices(n,anchor,up):
    approx=anchor*up
    return sorted({i for i in (0,1,2,n-3,n-2,n-1,
        approx-3,approx-1,approx,approx+1,approx+3)
        if 0<=i<n})


def checked_disagreement(actual,ideal,budget,where):
    with mp.workprec(384):
        error=abs(mp.mpf(actual)-ideal)
        demand(error<=mp.mpf(budget),
               f'{where}: observed {actual.hex()} differs by {mp.nstr(error,30)} '
               f'(bound={budget:.6g})')
        return float(error)



def finite_native_src(op, filtered, native, where):
    """Source-derived FFT4G stage allowance; not a universal FFT proof.

    The finite samples are checked against independently composed exact
    source tap/phase words. 512 log2(N) per FFT stage is a provisional,
    explicit butterfly allowance, not a licensed error estimate for all
    FFT4G inputs or all floating point environments.
    """
    demand(len(op.stages)==2 and all(st.kind==2 for st in op.stages) and
           math.prod(st.L for st in op.stages)==32,
           f'{where}: unsupported actual native SRC decomposition')
    peak=max(abs(x) for x in filtered)
    l1=math.prod(st.L*math.fsum(abs(x) for x in st.coeff)
                 for st in op.stages)
    fft_steps=sum(math.ceil(math.log2(st.dft_length)) for st in op.stages)
    bound=512*fft_steps*2**-53*peak*l1+16*2**-1074
    picked=sorted({0,1,2,len(native)//2-1,len(native)//2,
                   len(native)//2+1,len(native)-2,len(native)-1})
    cases=[]
    for n in picked:
        row=op.exact_row(n,len(filtered),precision=140)
        ideal={}
        for bits in PRECISIONS:
            with mp.workprec(bits):
                ideal[bits]=mp.fsum(w*mp.mpf(filtered[k]) for k,w in row.items())
        convergence(ideal,mp.mpf(l1*peak),f'{where}/native/{n}')
        error=checked_disagreement(native[n],ideal[384],bound,
                                   f'{where}/native/{n}')
        cases.append({'index':n,'effective_source_terms':len(row),
                      'absolute_error':error,'source_fft_roundoff_screen':bound})
    return cases,bound


def check_scaled(native,scaled,headroom,where):
    demand(len(native)==len(scaled) and 0.<headroom<=1.,
           f'{where}: invalid observed scaling extent or factor')
    # C uses native[j] *= (.5 * gain), not two sequential multiplications.
    scale=.5*headroom
    maxerr=0.
    for j,(actual,observed) in enumerate(zip(native,scaled)):
        target=actual*scale
        error=abs(observed-target)
        bound=6*2**-53*abs(actual)*scale+4*2**-1074
        demand(error<=bound,
               f'{where}/resonator-input/{j}: scaling error {error} > {bound}')
        maxerr=max(maxerr,error)
    return maxerr

def execute(source:Path,exporter:Path,src_probe:Path,cascade:Path,results:Path):
    for binary in (exporter,src_probe,cascade):demand(binary.is_file(),f'absent: {binary}')
    results.mkdir(parents=True,exist_ok=True)
    att=verify_frozen_encoder_frontend(source)
    rows=[];controls=[];snapshots={};max_src_err=0.;max_cascade_err=0.
    native_checks=[];max_native_err=0.;attenuated_checks=[];snapshot_controls={}
    with tempfile.TemporaryDirectory(prefix='p08-cascade-',dir=results) as d:
        tmp=Path(d)
        for multiplier,native in ((2,2822400),(4,5644800)):
            working=SOURCE_RATE*multiplier
            snap=tmp/f'stage-{multiplier}.json'
            invoke([exporter,SOURCE_RATE,working,snap])
            accepted=REFERENCE/f'stage-{multiplier}.json'
            verify_stage_snapshot(accepted.read_bytes(), snap.read_bytes(), multiplier)
            snapshot_controls[str(multiplier)]=stage_snapshot_controls(
                accepted.read_bytes(), snap.read_bytes(), multiplier)
            # Independently reconstruct/validate the actual packed bins too.
            stage_op=load_snapshot(snap)
            demand(stage_op.input_hz==SOURCE_RATE and stage_op.output_hz==working
                   and len(stage_op.stages)==1,
                   f'unexpected actual SRC stage decomposition at {working} Hz')
            stage=stage_op.stages[0]
            native_snap=tmp/f'native-src-{multiplier}.json'
            invoke([exporter,working,native,native_snap])
            native_op=load_snapshot(native_snap)
            demand(native_op.input_hz==working and native_op.output_hz==native,
                   f'{multiplier}: exported native SRC clock is incorrect')
            native_store=results/f'native-src-stage-{multiplier}.json'
            native_store.write_bytes(native_snap.read_bytes())
            snapshots[f'{multiplier}-native']={
                'path':native_store.name,'sha256':sha256(native_store),
                'stage_count':len(native_op.stages),
                'fft_taps':[x.dft_taps for x in native_op.stages],
                'fft_lengths':[x.dft_length for x in native_op.stages]}
            demand(stage.kind==2 and stage.L==multiplier and stage.M==1,
                   f'unsupported primitive at {working} Hz: no speculative model')
            snap_store=results/f'src-stage-{multiplier}.json'
            snap_store.write_bytes(snap.read_bytes())
            snapshots[str(multiplier)]={'path':snap_store.name,'sha256':sha256(snap_store),
                                        'stage_count':len(stage_op.stages),
                                        'coeff_sha256':hashlib.sha256(
                                            struct.pack(f'<{len(stage.coeff)}d',*stage.coeff)).hexdigest(),
                                        'dft_taps':stage.dft_taps,
                                        'phase':{'L':stage.L,'M':stage.M,'post_peak':stage.dft_post_peak,
                                                 'preload':stage.preload,'remL':stage.remL}}
            bank=[float.fromhex(x) for x in att['fir_bank_f64_hex'][str(native//44100)]]
            actual_working=expected_length(FRAMES,working)
            actual_native=expected_length(FRAMES,native)
            demand(actual_working==FRAMES*multiplier,
                   'nonintegral count changes test model')
            for label,anchor,dual in INPUTS:
                key=f'dsd{native//44100}-{label}'
                p=tmp/key
                stage_result=json.loads(invoke([cascade,native,FRAMES,anchor,p,*(['dual'] if dual else [])]).stdout)
                demand(stage_result['source_frames']==FRAMES and
                       stage_result['working_frames']==actual_working and
                       stage_result['filtered_frames']==actual_working and
                       stage_result['native_frames']==actual_native,
                       f'{key}: incorrect actual finite SRC/FIR/native counts')
                working_words=unpack_f64(Path(str(p)+'.working.f64'),actual_working)
                filtered_words=unpack_f64(Path(str(p)+'.filtered.f64'),actual_working)
                native_words=unpack_f64(Path(str(p)+'.native.f64'),actual_native)
                scaled_words=unpack_f64(Path(str(p)+'.scaled.f64'),actual_native)
                max_scale_err=check_scaled(native_words,scaled_words,1.,key)
                native_rows,native_budget=finite_native_src(native_op,filtered_words,
                    native_words,key)
                native_checks.append({'rate_hz':native,'pattern':label,
                    'input_frames':actual_working,'output_frames':actual_native,
                    'observed_sha256':sha256(Path(str(p)+'.native.f64')),
                    'native_src_stage_rows':native_rows,'finite_screen':native_budget,
                    'resonator_input_scaled_sha256':sha256(Path(str(p)+'.scaled.f64')),
                    'max_resonator_input_scale_error':max_scale_err})
                max_native_err=max(max_native_err,max(x['absolute_error'] for x in native_rows))
                if not dual:
                    independent=invoke([src_probe,'--impulse',SOURCE_RATE,
                                        working,FRAMES,anchor])
                    demand(independent.stdout==Path(str(p)+'.working.f64').read_bytes(),
                           f'{key}: composite R stage differs from independent P07 SRC')
                source_signal=nonzero_source(anchor,dual)
                prim_budget,l1src=primitive_bound(stage,source_signal)
                max_raw=0.;max_filtered=0.;max_conv1=0.;max_conv2=0.
                idx=sampled_indices(actual_working,anchor,multiplier)
                for j in idx:
                    values={b:oracle_src(stage,j,source_signal,b) for b in PRECISIONS}
                    if label=='composed' and j in (anchor*multiplier, anchor*multiplier+1,anchor*multiplier+3):
                        check_exact_reference(values[192],
                            exact_rational_src(stage,j,source_signal),l1src,
                            f'{key}/source-SRC/{j}')
                    c1,c2=convergence(values,mp.mpf(l1src),f'{key}/src/{j}')
                    max_conv1=max(max_conv1,float(mp.mpf(c1)))
                    max_conv2=max(max_conv2,float(mp.mpf(c2)))
                    err=checked_disagreement(working_words[j],values[384],
                                             prim_budget,f'{key}/SRC/{j}')
                    max_raw=max(max_raw,err)
                    if label=='composed' or j in (0,1,actual_working-1):
                        fir_values={b:oracle_fir(stage,j,source_signal,bank,
                                                 actual_working,b) for b in PRECISIONS}
                        convergence(fir_values,mp.mpf(l1src)*mp.fsum(abs(x) for x in bank),
                                    f'{key}/FIR/{j}')
                        # Propagate source error through L1 FIR, and account for
                        # 1+3*half separate-rounding operations in its scalar.
                        l1_fir=math.fsum(abs(x) for x in bank)
                        ops=1+3*(len(bank)//2)
                        gamma=(ops*2**-53)/(1-ops*2**-53)
                        bound=prim_budget*l1_fir+gamma*l1_fir*max(source_signal.values(),
                                key=abs).__abs__()*l1src+4e-15
                        f_err=checked_disagreement(filtered_words[j],fir_values[384],
                                                   bound,f'{key}/source SRC+FIR/{j}')
                        max_filtered=max(max_filtered,f_err)
                max_src_err=max(max_src_err,max_raw)
                max_cascade_err=max(max_cascade_err,max_filtered)
                rows.append({'rate_hz':native,'pattern':label,'anchor':anchor,
                             'source_frames':FRAMES,'working_frames':actual_working,
                             'filtered_frames':actual_working,'native_frames':actual_native,
                             'checked_working_indices':idx,
                             'raw_sha256':sha256(Path(str(p)+'.working.f64')),
                             'filtered_sha256':sha256(Path(str(p)+'.filtered.f64')),
                             'prim_bound_abs':prim_budget,
                             'max_src_abs_error':max_raw,
                             'max_cascade_abs_error':max_filtered,
                             'convergence_192_256_max':max_conv1,
                             'convergence_256_384_max':max_conv2})
                if label=='composed':
                    gain_p=tmp/(key+'-headroom3')
                    gain_info=json.loads(invoke([cascade,native,FRAMES,anchor,
                        gain_p,'dual','headroom3']).stdout)
                    headroom=float.fromhex(gain_info['headroom_factor'])
                    demand(0.<headroom<1.,'invalid actual 3dB headroom factor')
                    gain_native_path=Path(str(gain_p)+'.native.f64')
                    gain_scaled_path=Path(str(gain_p)+'.scaled.f64')
                    gain_native=unpack_f64(gain_native_path,actual_native)
                    gain_scaled=unpack_f64(gain_scaled_path,actual_native)
                    demand(gain_native_path.read_bytes()==Path(str(p)+'.native.f64').read_bytes(),
                           f'{key}: headroom altered pre-gain binary64 native interpolator')
                    gain_error=check_scaled(gain_native,gain_scaled,headroom,key+'/headroom3')
                    attenuated_checks.append({'rate_hz':native,'headroom_db':3.,
                         'headroom_factor_hex':headroom.hex(),
                         'scaled_sha256':sha256(gain_scaled_path),
                         'max_resonator_input_scale_error':gain_error,
                         'pre_gain_native_sha256':sha256(gain_native_path),
                         'comparison':'actual 3dB test factor after prefilter/native SRC, before certified resonator'})
                    mid=anchor*multiplier
                    # Wrong phase perturbs SRC and the FIR, even if DSD bits
                    # themselves might not change for a quiet sample.
                    with mp.workprec(384):
                        ideal=oracle_src(stage,mid,source_signal,384)
                        wrong=oracle_src(stage,mid,source_signal,384,shift=1)
                        difference=abs(ideal-wrong)
                        demand(difference>mp.mpf(prim_budget)*10,
                               f'{key}: wrong SRC phase escaped')
                        j=mid
                        correct=oracle_fir(stage,j,source_signal,bank,actual_working,384)
                        shifted=oracle_fir(stage,j,source_signal,bank,actual_working,384,wrong_phase=True)
                        fir_diff=abs(correct-shifted)
                        demand(fir_diff>mp.mpf(prim_budget)*10,
                               f'{key}: wrong FIR centering escaped')
                    # Actual physical tail loss/duplication is injected and
                    # read back in qualification/verify.py. A bare inequality
                    # between n and n-1 would not be an observed stage fault.
                    controls.extend([{'rate_hz':native,'kind':'wrong-SRC-phase',
                        'difference':mp.nstr(difference,24),'status':'REJECTED'},
                        {'rate_hz':native,'kind':'wrong-FIR-centering',
                         'difference':mp.nstr(fir_diff,24),'status':'REJECTED'}])
        demand(len(rows)==8 and len(native_checks)==8 and
               len(attenuated_checks)==2 and len(controls)==4,'missing primitive/cascade cases or mutants')
    return {'schema':'phase08-src-fir-short-reference/2','status':'PASS',
        'scope':'FINITE_SOURCE_SRC_PREFILTER_AND_NATIVE_SRC_SAME_OPERATOR_WITNESSES_NOT_UNIVERSAL_FFT_PROOF',
        'precision_bits':[192,256,384],
        'frozen_encoder_frontend_sha256':{name:sha256(source/name)
                        for name in FRONTEND_FROZEN_FILES},
        'source_sha256':{name:sha256(source/name) for name in (
           'src/rate.c','src/pcmdsd.c','src/pcmdsd_coeffs.h',
           'src/rate_internal.h','tests/dsd/test_p15_src_stage_export.c',
           'tests/dsd/p15_src_bound_operator.py','tests/dsd/test_p07_reference.c',
           'tests/pcm64/qualification/cascade_probe.c',
           'tests/pcm64/qualification/reference_cascade.py')},
        'binary_sha256':{name:sha256(binary) for name,binary in (
            ('src_exporter',exporter),('src_probe',src_probe),('cascade_probe',cascade))},
        'snapshots':snapshots,'primitive_and_composed_cases':rows,
        'exact_w2_fft_source_sha256':_W2_FFT_SOURCE,
        'exact_w2_fft_bin_transitions':_W2_FFT_BIN_TRANSITIONS,
        'snapshot_mutations_rejected':snapshot_controls,
        'negative_controls':controls,'native_src_witnesses':native_checks,
        'native_src_witness_count':len(native_checks),
        'nonzero_headroom_resonator_input_checks':attenuated_checks,
        'max_native_src_abs_error':max_native_err,'max_src_abs_error':max_src_err,
        'max_cascade_abs_error':max_cascade_err,
        'reference_method':'actual source-bound design tap words; separately computed 192/256/384-bit phase-indexed zero-extended rational LPF and chronological FIR',
        'roundoff_limit':'source FFT butterfly allowance 256 * ceil(log2 FFT size) * 2^-53 * L1, capped at existing P07 5e-10 interior tolerance; centered scalar FIR gamma_(1+3*half) * FIR L1 and source-error L1 propagation',
        'separate_rounding':'FIR center + symmetric pairs, not contracted FMA',
        'limitations':'Finite source-bound native 32x and pre-resonator gain inputs checked; no universal FFT4G roundoff proof, platform-wide pow bound, D11 owner acceptance, or 256-dB noise-floor certificate'}


def main():
    parser=argparse.ArgumentParser()
    parser.add_argument('--source',type=Path,required=True)
    parser.add_argument('--exporter',type=Path,required=True)
    parser.add_argument('--src-probe',type=Path,required=True)
    parser.add_argument('--cascade-probe',type=Path,required=True)
    parser.add_argument('--results',type=Path,required=True)
    args=parser.parse_args()
    results=args.results.resolve();results.mkdir(parents=True,exist_ok=True)
    receipt=results/'independent-primitive-cascade.json'
    receipt.unlink(missing_ok=True)
    try:
        report=execute(args.source.resolve(),args.exporter.resolve(),
                       args.src_probe.resolve(),args.cascade_probe.resolve(),results)
        receipt.write_text(json.dumps(report,indent=2,sort_keys=True,allow_nan=False)+'\n')
    except Exception as error:
        receipt.unlink(missing_ok=True)
        print(f'FAIL SRC primitive/cascade: {type(error).__name__}: {error}',file=sys.stderr)
        return 1
    print(f'PASS primitive/cascade: {len(report["primitive_and_composed_cases"])} physical cases '
          f'at two rates, 192/256/384-bit, {len(report["negative_controls"])} mutations')
    return 0

if __name__=='__main__':raise SystemExit(main())
