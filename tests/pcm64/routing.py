#!/usr/bin/env python3
"""Phase 04/05A routing plus Phase 05B qualified DSD decoder regression.

Prove exact native identity/gain or qualified DSD reconstruction shapes, and
preserve legacy/auto, bitstream and approved compatibility exemptions.
"""
from __future__ import annotations
import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import platform
import shutil
import struct
import subprocess
import sys
import tempfile
import time
from binary_receipts import executable_libraries
from flac_fixtures import codes as flac_codes, raw_pcm as flac_raw_pcm, name as flac_name


def sha(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for chunk in iter(lambda: f.read(1 << 20), b''):
            h.update(chunk)
    return h.hexdigest()


def check(ok, message):
    if not ok:
        raise AssertionError(message)


def little_wave(path, frames=71, bits=24, channels=2):
    width=bits//8
    data=b''.join(((i*1234567)%(1<<bits)).to_bytes(width,'little')
                  for i in range(frames*channels))
    fmt=struct.pack('<HHIIHH',1,channels,44100,44100*channels*width,channels*width,bits)
    body=b'fmt '+struct.pack('<I',16)+fmt+b'data'+struct.pack('<I',len(data))+data
    path.write_bytes(b'RIFF'+struct.pack('<I',len(body)+4)+b'WAVE'+body)


def float64_wave(path):
    """Valid WAVEFORMATEX IEEE FLOAT64 with cbSize=0 and fact chunk."""
    samples=(2.**-40, 0.1, -0.0, 1.2, 0.5)
    fmt=struct.pack('<HHIIHHH',3,1,44100,44100*8,8,64,0)
    raw=struct.pack('<5d',*samples)
    body=(b'fmt '+struct.pack('<I',len(fmt))+fmt+
          b'fact'+struct.pack('<II',4,len(samples))+
          b'data'+struct.pack('<I',len(raw))+raw)
    path.write_bytes(b'RIFF'+struct.pack('<I',len(body)+4)+b'WAVE'+body)
    return samples


def dsf_at_rate(src,dst,from_hz,to_hz):
    """Change only the standard DSF fmt sample-clock field (offset 56)."""
    data=bytearray(src.read_bytes())
    check(data[:4]==b'DSD ' and data[28:32]==b'fmt ' and
          struct.unpack_from('<I',data,56)[0]==from_hz,
          'DSF source metadata unexpected')
    struct.pack_into('<I',data,56,to_hz)
    dst.write_bytes(data)


def sparse_rf64(path, data_bytes):
    fmt=struct.pack('<HHIIHH',1,1,8000,8000,1,8)
    ds64=struct.pack('<QQQI',data_bytes+72,data_bytes,data_bytes,0)
    header=(b'RF64'+struct.pack('<I',0xffffffff)+b'WAVE'+
            b'ds64'+struct.pack('<I',len(ds64))+ds64+
            b'fmt '+struct.pack('<I',16)+fmt+
            b'data'+struct.pack('<I',0xffffffff))
    with open(path,'wb') as f:
        f.write(header)
        f.truncate(len(header)+data_bytes+(data_bytes&1))
    return len(header)


def main():
    parser=argparse.ArgumentParser()
    parser.add_argument('--sox',type=Path,required=True)
    parser.add_argument('--probe',type=Path,required=True)
    parser.add_argument('--results',type=Path,required=True)
    args=parser.parse_args()
    results=args.results.resolve();results.mkdir(parents=True,exist_ok=True)
    receipt=results/'routing.json';receipt.unlink(missing_ok=True)
    source=Path(__file__).resolve().parents[2]
    fixture=Path(__file__).resolve().parent/'fixtures'/'phase04'
    sox=args.sox.resolve();probe=args.probe.resolve()
    commands=[];checks={};gates={}
    caps=subprocess.run([str(probe),'capabilities'],capture_output=True,text=True,timeout=10)
    check(caps.returncode==0,f'native probe capability failed: {caps.stderr}')
    capabilities=dict(x.split('=',1) for x in caps.stdout.splitlines() if '=' in x)
    native_ready=capabilities.get('native_build')=='ENABLED' and capabilities.get('native_dsp')=='OK'
    if capabilities.get('native_build')=='ENABLED' and capabilities.get('native_host')=='SUPPORTED':
        check(native_ready,'enabled/supported native arithmetic guard failed (must not silently skip)')
    gates['native_probe_capability']=capabilities
    try:
        with tempfile.TemporaryDirectory(prefix='pcm64-phase04-') as tmp:
            work=Path(tmp);wav=work/'source.wav';little_wave(wav)
            dsd=fixture/'short-dsd64-stereo.dsf'
            check(dsd.is_file(),'missing persistent DSD fixture')
            def run(name,argv,expect=None,stdin=None,program=None):
                cmd=[str(program or sox),*map(str,argv)]
                before=time.monotonic_ns()
                cp=subprocess.run(cmd,stdout=subprocess.PIPE,stderr=subprocess.PIPE,
                                  input=stdin,timeout=35,check=False)
                c={'name':name,'argv':cmd,'rc':cp.returncode,
                   'elapsed_ns':time.monotonic_ns()-before,
                   'stdout':cp.stdout.decode('utf-8','replace')[-65536:],
                   'stderr':cp.stderr.decode('utf-8','replace')[-65536:]}
                commands.append(c)
                if expect is not None:check(cp.returncode==expect,
                    f'{name}: exit {cp.returncode} != {expect}; stderr {c["stderr"][-1200:]}')
                return cp
            def plan(name,argv,policy=None,eligible=None,reason=None,steps=None,pcm=None):
                cp=run(name,['--plan',*argv],0)
                try: obj=json.loads(cp.stdout)
                except ValueError as err: raise AssertionError(f'{name}: invalid JSON: {err}; {cp.stdout[-1200:]}')
                commands[-1]['parsed_plan']=obj
                prec=obj['precision']
                if policy is not None:check(prec['requested']==policy,f'{name}: policy: {prec}')
                if eligible is not None:check(prec['graph_eligible'] is eligible,
                    f'{name}: graph eligibility: {prec}')
                if pcm is not None:check(prec['pcm_present'] is pcm,f'{name}: pcm: {prec}')
                if reason is not None:check(reason in (prec['fallback_or_refusal_reason'] or ''),
                    f'{name}: wrong first refusal: {prec}')
                if steps is not None:check([s['name'] for s in obj['steps']]==steps,
                    f'{name}: wrong ordered steps: {[s["name"] for s in obj["steps"]]}')
                if prec['actual_route']=='native-binary64-pcm':
                    check(prec['runner_available'],f'{name}: native execution with no runner')
                    check(prec['requested']=='64' and
                          prec['actual_route']=='native-binary64-pcm' and
                          prec['actual_pcm_engine']=='ieee754.binary64' and
                          prec['binary64_pcm_processing'] is True and
                          prec['refused'] is False and
                          obj['combiner']['domain'] in ('PCM_AUDIO','DSD_NATIVE') and
                          obj['output']['domain']=='PCM_AUDIO' and
                          obj['encoder_count']==0 and
                          obj['input_decoder_count']+obj['graph_decoder_count']
                              in (0, 1) and
                          (obj['input_decoder_count']+obj['graph_decoder_count'] == 0 or
                           (len(obj['inputs'])==1 and
                            obj['inputs'][0]['native_domain']=='DSD_NATIVE')),
                          f'{name}: native runner escaped qualified PCM/DSD shapes: {prec}')
                elif prec['actual_route']=='native-binary64-encode':
                    # Phase 06A enables only source PCM -> frozen DSD64/128;
                    # preserve the strict route boundary for every other graph.
                    check(prec['runner_available'] and prec['requested']=='64' and
                          prec['actual_pcm_engine']=='ieee754.binary64' and
                          prec['binary64_pcm_processing'] is True and
                          prec['refused'] is False and
                          obj['output']['domain']=='DSD_NATIVE' and
                          obj['encoder_count']==1 and
                          obj['input_decoder_count']==0 and
                          obj['graph_decoder_count']==0 and
                          len(obj['inputs'])==1 and
                          obj['inputs'][0]['native_domain']=='PCM_AUDIO' and
                          obj['output']['rate_hz'] in (2822400,5644800),
                          f'{name}: unqualified native encoder graph admitted: {prec}')
                else:
                    check(prec['actual_pcm_engine']!='ieee754.binary64' and
                          prec['binary64_pcm_processing'] is False,
                          f'{name}: unavailable runner claims native processing: {prec}')
                check('actual descriptor' in prec['output_descriptor'] or
                      'descriptor' in prec['output_descriptor'] or
                      'symlink' in prec['output_descriptor'] or
                      'destination' in prec['output_descriptor'] or
                      'FIFO' in prec['output_descriptor'],
                      'descriptor preflight must be provisional')
                return obj
            # Exact comparison of supplied RF64/RIFF samples through native
            # query and dump, not simply an acceptance-status comparison.
            pairs=[('libsndfile-float32.rf64','libsndfile-float32.wav'),
                   ('rf64-pcm-ds64-table-entry.wav','riff-pcm-table-case-same-audio.wav'),
                   ('rf64-pcm-nofact-ds64count0.wav','riff-pcm-same-audio.wav'),
                   ('rf64-pcm-nofact-ds64count8.wav','riff-pcm-same-audio.wav')]
            for left,right in (pairs if native_ready else []):
                outputs=[]
                for fname in (left,right):
                    path=fixture/fname
                    check(path.is_file(),f'absent RF64 fixture {fname}')
                    query=subprocess.run([str(probe),'query',str(path)],capture_output=True,timeout=10)
                    dump=subprocess.run([str(probe),'dump',str(path)],capture_output=True,timeout=10)
                    check(query.returncode==0 and dump.returncode==0,
                          f'{fname}: native probe failed: {query.stderr!r}; {dump.stderr!r}')
                    outputs.append((query.stdout,dump.stdout))
                    commands.append({'name':'rf64-native-'+fname,'argv':[str(probe),'query/dump',str(path)],
                                     'query_rc':query.returncode,'dump_rc':dump.returncode,
                                     'query_stdout':query.stdout.decode('utf-8','replace')[-3000:],
                                     'dump_sha256':hashlib.sha256(dump.stdout).hexdigest(),
                                     'source_sha256':sha(path)})
                check(outputs[0][1]==outputs[1][1],f'RF64/RIFF decoded audio differs: {left}')
                checks['native_rf64_pair_'+left]='PASS'
            gates['native_rf64_supplied_pairs']='PASS' if native_ready else (
                'NOT_RUN: native probe unavailable (disabled build or unsupported host)')
            # Two approved compatibility exceptions are tested by executing
            # real SoX behavior, not by checking source strings.
            for value in (0x7ffff000,0x7fffffff,0xffffffff):
                path=work/f'legacy-ds64-{value:08x}.wav'
                sparse_rf64(path,value)
                cp=run(f'legacy-ds64-exact-{value:08x}',['--i','-s',path],0)
                check(cp.stdout.strip()==str(value).encode(),
                      f'ds64 {value:#x}: reported {cp.stdout!r} instead of exact size')
                checks[f'legacy_ds64_exact_{value:08x}']='PASS'
                path.unlink()
            gates['approved_legacy_rf64_ds64_sizes']='PASS'
            # This gate is executed by io-flac in an uninstalled plugin build.
            # Do not conflate static library / unavailable headers with plugin success.
            gates['approved_single_ld_library_path_plugin']='NOT_RUN: no libFLAC plugin in this build; io-flac plugin topology validates actual dlopen'
            # Actual strict/auto routing and first refusal reasons.
            output=work/'new-output.wav'
            base=['-D',dsd,'-b','24',output]
            plan('dsd-explicit-decoder-gain',['--precision','64',*base,'dsdpcm','96000','gain','-3'],
                 policy='64',eligible=True,steps=['dsdpcm','gain'],pcm=True)
            plan('dsd-implicit-residual-src',['--precision','64','-D',dsd,'-r','96000','-b','24',output,'gain','-3'],
                 policy='64',eligible=False,reason='implicit_pcm_rate',
                 steps=['implicit_dsdpcm','gain','implicit_pcm_rate'])
            p=plan('dsd-ordered-gains',['--precision','64',*base,'dsdpcm','96000','gain','-3','gain','-6'],
                   policy='64',eligible=True,steps=['dsdpcm','gain','gain'])
            factors=[s['gain_factor'] for s in p['steps'] if s['name']=='gain']
            check(len(factors)==2 and math.isclose(factors[0],10**(-3/20),rel_tol=1e-14)
                  and math.isclose(factors[1],10**(-6/20),rel_tol=1e-14),
                  f'gain factors were changed or folded: {factors}')
            checks['separate_ordered_gain_factors']='PASS'
            vol=plan('dsd-input-volume',['--precision','64','-D','-v','0.5',dsd,
                       '-b','24',output],policy='64',pcm=True)
            check(math.isclose(vol['inputs'][0]['volume'],0.5,rel_tol=0,abs_tol=1e-16),
                  'source volume not retained at original position')
            check(vol['input_decoder_count']+vol['graph_decoder_count']==1,
                  'input decode must not be counted twice')
            checks['volume_decode_once']='PASS'
            p=plan('pcm-copy',['--precision','64',wav,'-b','24',output],policy='64',eligible=True,steps=[],pcm=True)
            p=plan('pcm-gain',['--precision','64','-D',wav,'-b','24',output,'gain','-3'],
                   policy='64',eligible=True,steps=['gain'])
            p=plan('pcm-auto',['--precision','auto',wav,'-b','24',output],policy='auto',pcm=True)
            check(p['precision']['actual_route']=='legacy-effects', 'PCM auto must be legacy')
            p=plan('pcm-32',['--precision','32',wav,'-b','24',output],policy='32',pcm=True)
            check(p['precision']['actual_route']=='legacy-effects', 'PCM32 must be legacy')
            p=plan('dsd-auto',['--precision','auto',*base,'dsdpcm','96000'],policy='auto')
            check(p['precision']['actual_route']=='legacy-effects','DSD auto not authorized for native')
            p=plan('dsd-32',['--precision','32',*base,'dsdpcm','96000'],policy='32')
            check(p['precision']['actual_route']=='legacy-effects','DSD32 must be legacy')
            pure=work/'native-copy.dff'
            p=plan('dsd-bit-domain',['--precision','64',dsd,pure],policy='64',pcm=False,steps=[])
            check(p['precision']['actual_pcm_engine']=='none' and not p['precision']['refused'],
                  'native DSD bit copy must not demand PCM runner')
            run('native-dsd-bit-repack',['--precision','64',dsd,pure],0)
            check(pure.is_file() and pure.stat().st_size>0,'bit copy produced no DFF')
            commands[-1]['output_sha256']=sha(pure)
            checks['pure_dsd_bit_domain_execution']='PASS'
            # Corrective D-01: input decoder clock, not only encoder output,
            # governs native graph eligibility. A bit-only repack is exempt.
            high_fixture=source/'tests/dsd/fixtures/p18'
            dsd128=work/'derived-dsd128.dsf'
            dsd256=work/'derived-dsd256.dsf'
            dsf_at_rate(dsd,dsd128,2822400,5644800)
            dsf_at_rate(high_fixture/'p18-22579200-dsf-1-2-17.dsf',
                        dsd256,22579200,11289600)
            # Owner 2026-12-24: the DSD64/128-only binary64 decoder gate was a
            # stale limit (rebuilt DSD256/512/1024 delivered); every rate with a
            # reconstruction front end now takes the native binary64 route.
            rate_cases=[('64',dsd,True),('128',dsd128,True),
                        ('256',dsd256,True),
                        ('512',high_fixture/'p18-22579200-dsf-1-2-17.dsf',True),
                        ('1024',high_fixture/'p18-45158400-dsf-1-1-1.dsf',True)]
            for label,src,eligible in rate_cases:
                p=plan('dsd-input-clock-'+label,
                       ['--precision','64','-D',src,'-b','24',output],
                       policy='64',eligible=eligible,pcm=True,
                       reason=None if eligible else 'decoder qualified only at DSD64 and DSD128')
                check(p['input_decoder_count']+p['graph_decoder_count']==1,
                      'decoder not present: '+label)
                if eligible and native_ready:
                    check(not p['precision']['refused'] and
                          p['precision']['actual_route']=='native-binary64-pcm' and
                          p['precision']['binary64_pcm_processing'] is True,
                          'qualified DSD decoder must acquire Phase05B runner: '+label)
                elif eligible:
                    # The decoder remains a qualified graph shape, but this
                    # build explicitly lacks native F64 arithmetic.  Verify
                    # the early refusal instead of demanding a nonexistent
                    # runner; the decode oracle is separately NOT_RUN.
                    check(p['precision']['refused'] and
                          p['precision']['actual_route']=='refused-before-output' and
                          not p['precision']['runner_available'],
                          'disabled native build falsely advertises decoder: '+label)
                    gates['phase05b_native_decode']='NOT_RUN: --disable-native-f64'
                else:
                    check(p['precision']['refused'] and
                          p['precision']['actual_pcm_engine']=='none',
                          'unqualified DSD256+ PCM route must still refuse: '+label)
                checks['dsd_decoder_input_rate_'+label]='PASS'
            for label,src in [('512',rate_cases[3][1]),('1024',rate_cases[4][1])]:
                dest=work/('pure-high-rate-'+label+'.dff')
                p=plan('dsd-high-rate-bit-only-'+label,
                       ['--precision','64',src,dest],policy='64',eligible=True,pcm=False)
                check(not p['precision']['refused'] and
                      p['precision']['actual_pcm_engine']=='none' and
                      p['precision']['actual_route']=='legacy-bitstream',
                      'DSD repack incorrectly acquired PCM route: '+label)
                run('dsd-high-rate-repack-'+label,['--precision','64',src,dest],0)
                check(dest.stat().st_size>0,'DSD high-rate repack empty: '+label)
                checks['high_rate_bit_repack_'+label]='PASS'
            # Corrective D-02: the legacy builder inserts automatic dither for
            # an effect-free precision reduction, invisible in plan steps.
            wav16=work/'source16.wav';little_wave(wav16,bits=16)
            for label,src in [('integer24',wav)]:
                p=plan('implicit-dither-'+label,['--precision','64',src,'-b','16',output],
                       policy='64',eligible=False,steps=[],reason='implicit automatic dither')
                checks['effect_free_dither_refusal_'+label]='PASS'
                plan('no-auto-dither-'+label,['--precision','64','-D',src,'-b','16',output],
                     policy='64',eligible=True,steps=[])
                checks['effect_free_dither_disabled_'+label]='PASS'
            plan('pcm16-identity',['--precision','64',wav16,'-b','16',output],
                 policy='64',eligible=True,steps=[])
            checks['pcm16_identity_eligible']='PASS'
            # Corrective D-03: native reader capability does not imply that
            # the selected legacy signed-int32 execution preserves float64.
            f64=work/'valid-float64.wav';samples=float64_wave(f64)
            for policy in ('32','auto'):
                p=plan('float64-legacy-'+policy,
                       ['--precision',policy,'-D',f64,'-e','floating-point','-b','64',output],
                       policy=policy,pcm=True)
                norm=p['precision']['input_normalization'][0]
                check(p['inputs'][0]['pcm64_reader_eligible'] is True and
                      norm['source_decode_exact'] is False and
                      'legacy signed int32' in norm['normalization'] and
                      'preserved' not in norm['normalization'] and
                      p['precision']['actual_pcm_engine']=='sox_sample_t.int32' and
                      p['precision']['binary64_pcm_processing'] is False,
                      'legacy FLOAT64 erroneously claimed exact: '+policy)
                checks['float64_legacy_plan_'+policy]='PASS'
            p=plan('float64-strict-native',['--precision','64','-D',f64,
                   '-e','floating-point','-b','64',output],policy='64',eligible=True)
            check(p['precision']['input_normalization'][0]['source_decode_exact'] is True and
                  p['precision']['bit_exact_interchange'] is True and
                  p['precision']['actual_pcm_engine']=='ieee754.binary64' and
                  p['precision']['runner_available'] is True,
                  'native strict FLOAT64 plan does not claim real exact ingress')
            checks['float64_strict_exact_native_plan']='PASS'
            for label,src in [('float64',f64)]:
                plan('float64-auto-dither',['--precision','64',src,'-b','16',output],
                     policy='64',eligible=False,steps=[],reason='implicit automatic dither')
                plan('float64-no-dither',['--precision','64','-D',src,'-b','16',output],
                     policy='64',eligible=True,steps=[])
                checks['float64_dither_policy']='PASS'
            for policy in ('32','auto'):
                dest=work/('legacy-float-'+policy+'.wav')
                run('float64-executed-'+policy,
                    ['--precision',policy,'-R','-D',f64,'-e','floating-point','-b','64',dest],0)
                data=dest.read_bytes();pos=data.find(b'data')
                check(pos>=0,'legacy FLOAT64 WAV output missing data chunk')
                copied=struct.unpack_from('<5d',data,pos+8)
                check(copied[0]==0. and copied[1]!=samples[1] and
                      math.copysign(1.,copied[2])>0. and copied[3]<1.,
                      f'FLOAT64 legacy quantization expectations changed: {copied}')
                commands[-1]['output_sha256']=sha(dest)
                checks['float64_actual_legacy_quantization_'+policy]='PASS'
            check(sha(work/'legacy-float-32.wav')==sha(work/'legacy-float-auto.wav'),
                  'legacy float64 audio differs between explicit32 and auto')
            checks['float64_legacy_audio_32_auto_identical']='PASS'
            # Reports from a successful DSD conversion must use the same
            # actual int32 facts as plans, not potential native reader facts.
            rpt=work/'float64-to-dsd-report.json'
            run('float64-dsd-executed-report',
                ['--precision','32','-R','-D','--report',rpt,f64,work/'float64.dsf'],0)
            reported=json.loads(rpt.read_text())
            observed=reported['precision']['input_normalization'][0]
            check(observed['source_decode_exact'] is False and
                  'legacy signed int32' in observed['normalization'] and
                  reported['precision']['actual_pcm_engine']=='sox_sample_t.int32' and
                  reported['precision']['binary64_pcm_processing'] is False,
                  'success report claims legacy FLOAT64 PCM is exact')
            checks['float64_successful_dsd_report_truth']='PASS'
            # Negative semantic mutation of a *real executed* SoX report.
            # A legacy graph must never acquire an IEEE binary64 execution
            # identity just because its input file uses FLOAT64 storage.
            def validate_executed_engine(document):
                precision=document['precision']
                is_native=precision['actual_route']=='native-binary64-pcm'
                claimed_native=(precision['actual_pcm_engine']=='ieee754.binary64' or
                                precision['binary64_pcm_processing'] is True)
                check(is_native == claimed_native,
                      'execution route contradicts reported binary64 engine')
                check(precision['actual_pcm_engine']!='ieee754.binary64' or
                      precision['binary64_pcm_processing'] is True,
                      'binary64 processing field contradicts engine')
            validate_executed_engine(reported)
            negative=json.loads(rpt.read_text())
            check(negative['precision']['actual_route']!='native-binary64-pcm',
                  'negative semantic control must start from executed legacy SoX')
            negative['precision']['actual_pcm_engine']='ieee754.binary64'
            negative['precision']['binary64_pcm_processing']=True
            rejected=False
            try:
                validate_executed_engine(negative)
            except AssertionError:
                rejected=True
            check(rejected,'falsely labeling actual legacy execution binary64 passed semantic gate')
            checks['negative_legacy_executed_report_false_binary64_label']='PASS'
            gates['negative_semantic_legacy_engine_mutant']='PASS'
            # True exactness of simple integer inputs remains visible.
            p=plan('integer24-actual-exact',['--precision','32','-D',wav,'-b','24',output],
                   policy='32')
            check(p['precision']['input_normalization'][0]['source_decode_exact'] is True,
                  '24-bit integer PCM should be exact in signed int32 carrier')
            checks['legacy_integer24_source_decode_exact']='PASS'
            # D-04: lossless FLAC integer values are exact on the selected
            # historical int32 path, even if the native FLAC adapter is not
            # eligible (for example when FLAC is a libtool plugin). Test real
            # checked-in FLAC words against an independent integer oracle and
            # corresponding WAV, not against the planner's claim alone.
            supported_formats=run('flac-format-availability',['--help'])
            help_output=(supported_formats.stdout+supported_formats.stderr).decode('utf-8','replace')
            format_lines=[line for line in help_output.splitlines()
                          if line.startswith('AUDIO FILE FORMATS:')]
            flac_available=any('flac' in line.split(':',1)[1].split()
                               for line in format_lines)
            if flac_available:
                for bits,channels,frames in ((16,1,191),(24,2,4973)):
                    flac=source/'tests/pcm64/fixtures'/flac_name(bits,channels,frames)
                    check(flac.is_file(),'missing FLAC exactness fixture: '+str(flac))
                    raw=flac_raw_pcm(bits,flac_codes(bits,channels,frames))
                    width=bits//8
                    fmt=struct.pack('<HHIIHH',1,channels,48000,
                                    48000*channels*width,channels*width,bits)
                    wave_body=(b'fmt '+struct.pack('<I',len(fmt))+fmt+
                               b'data'+struct.pack('<I',len(raw))+raw)
                    wave=work/('flac-oracle-'+str(bits)+'.wav')
                    wave.write_bytes(b'RIFF'+struct.pack('<I',len(wave_body)+4)+
                                     b'WAVE'+wave_body)
                    args=['-R','-D',wave,'-t','raw','-e','signed-integer',
                          '-b',str(bits),'-']
                    decoded_wave=run('integer-wav-raw-'+str(bits),args,0)
                    check(decoded_wave.stdout==raw,
                          'independent WAV decoded codes mismatch: '+str(bits))
                    for policy in ('auto','32'):
                        p=plan('flac-exact-plan-'+str(bits)+'-'+policy,
                               ['--precision',policy,'-D',flac,'-b',str(bits),output],
                               policy=policy,pcm=True)
                        normalization=p['precision']['input_normalization'][0]
                        check(normalization['source_decode_exact'] is True and
                              'exactly represented' in normalization['normalization'] and
                              p['precision']['actual_pcm_engine']=='sox_sample_t.int32',
                              'lossless FLAC integer source incorrectly reported inexact: '+
                              str(bits)+' '+policy)
                        converted=run('flac-raw-'+str(bits)+'-'+policy,
                                     ['--precision',policy,'-R','-D',flac,
                                      '-t','raw','-e','signed-integer','-b',str(bits),'-'],0)
                        check(converted.stdout==raw and converted.stdout==decoded_wave.stdout,
                              'FLAC/WAV decoded source samples differ: '+str(bits)+' '+policy)
                        checks['flac_integer_exact_'+str(bits)+'_'+policy]='PASS'
                    report=work/('flac-dsd-'+str(bits)+'.json')
                    run('flac-dsd-report-'+str(bits),
                        ['--precision','32','-R','-D','--report',report,
                         flac,work/('flac-to-dsd-'+str(bits)+'.dsf')],0)
                    r=json.loads(report.read_text())['precision']
                    check(r['input_normalization'][0]['source_decode_exact'] is True and
                          'exactly represented' in r['input_normalization'][0]['normalization'] and
                          r['actual_pcm_engine']=='sox_sample_t.int32' and
                          r['binary64_pcm_processing'] is False,
                          'FLAC executed report misstates source exactness: '+str(bits))
                    checks['flac_dsd_report_exact_'+str(bits)]='PASS'
                gates['flac_legacy_integer_exactness']='PASS'
            else:
                gates['flac_legacy_integer_exactness']='NOT_RUN: FLAC reader not available in this build'
            # Effect-free 24-to-16 auto-dither still executes identically under
            # the three historical policy spellings.
            for label,policy in [('default',[]),('32',['--precision','32']),
                                 ('auto',['--precision','auto'])]:
                dest=work/('dither-legacy-'+label+'.wav')
                run('legacy-implicit-dither-'+label,[*policy,'-R',wav,'-b','16',dest],0)
                commands[-1]['output_sha256']=sha(dest)
            check(len({sha(work/('dither-legacy-'+n+'.wav')) for n in
                       ('default','32','auto')})==1,
                  'legacy automatic dither audio changed with precision policy')
            checks['implicit_dither_default_32_auto_audio_equal']='PASS'
            refusals=[
                ('unsupported-rate',['--precision','64','-D',wav,'-r','48000',output],'implicit_pcm_rate'),
                ('conventional-effect',['--precision','64','-D',wav,output,'highpass','300'],'conventional'),
                ('explicit-rate',['--precision','64','-D',wav,output,'rate','96000'],'conventional'),
                ('explicit-vol',['--precision','64','-D',wav,output,'vol','0.3'],'conventional'),
                ('scanning-gain',['--precision','64','-D',wav,output,'gain','-n'],'gain requires scanning'),
                ('auto-dither',['--precision','64',wav,'-b','16',output,'gain','-3'],'automatic dither'),
                ('explicit-dither',['--precision','64','-D',wav,output,'dither'],'conventional'),
                ('guard',['--precision','64','-G',wav,output],'-G/--norm'),
                ('norm',['--precision','64','--norm',wav,output],'-G/--norm'),
                ('remix',['--precision','64','-D',wav,output,'remix','1'],'channel'),
                ('unsupported-output',['--precision','64','-D',wav,work/'unsupported.aiff'],'native PCM output'),
                ('unsupported-source',['--precision','64','-D','-t','raw','-r','44100','-c','2',
                                       '-e','floating-point','-b','64',wav,'-b','24',output],
                 'actual input handler/header'),
                ('multi-input',['--precision','64','-D',wav,wav,output],'exactly one input')]
            for name,argv,want in refusals:
                target=next((Path(x) for x in argv if str(x).endswith(('new-output.wav','unsupported.aiff'))),None)
                check(target is not None,name+' target missing')
                target.write_bytes(b'SENTINEL\x00\xff'+name.encode())
                before=sha(target)
                cp=run('strict-refusal-'+name,argv,2)
                check(sha(target)==before,f'{name} truncated pre-existing destination')
                check(want in cp.stderr.decode('utf-8','replace'),
                      f'{name}: wrong first refusal: {cp.stderr[-600:]}')
                commands[-1]['destination_sha256_before_after']=before
                checks['strict_refusal_'+name]='PASS'
                target.unlink()
            # An unsupported SRC must fail at planning/preflight even when
            # the native coordinator is installed, for both destination states.
            for existing in (False,True):
                dest=work/('strict-existing.wav' if existing else 'strict-new.wav')
                if existing:dest.write_bytes(b'PRESERVE-STRICT-PCM')
                before=sha(dest) if existing else None
                cp=run('unsupported-src-existing='+str(existing),
                       ['--precision','64','-D',wav,'-r','48000',dest,'gain','-3'],2)
                check('implicit_pcm_rate' in cp.stderr.decode('utf-8','replace'),
                      f'wrong preflight SRC refusal: {cp.stderr[-500:]}')
                check((sha(dest)==before if existing else not dest.exists()),
                      f'unsupported SRC altered destination (existing={existing})')
                checks['strict_unsupported_src_preserves_existing='+str(existing)]='PASS'
            # Path inspection must be static and must not claim fstat/seek.
            if hasattr(os,'mkfifo'):
                fifo=work/'sink.fifo';os.mkfifo(fifo)
                p=plan('fifo-native-ineligible',['--precision','64','-D',wav,'-t','wav',fifo,'gain','-3'],
                       policy='64',eligible=False,reason='FIFO')
                checks['static_fifo_rejected']='PASS'
            real=work/'linked.wav';real.write_bytes(b'ALIAS-SENTINEL')
            symlink=work/'target-symlink.wav';symlink.symlink_to(real)
            p=plan('symlink-regular-provisional',['--precision','64','-D',wav,'-t','wav',symlink,'gain','-3'],
                   policy='64',eligible=True)
            check('symlink' in p['precision']['output_descriptor'],
                  'symlink target not correctly classified')
            dest_broken=work/'dangling.wav';dest_broken.symlink_to(work/'not-there.wav')
            p=plan('symlink-dangling-ineligible',['--precision','64','-D',wav,'-t','wav',dest_broken,'gain','-3'],
                   policy='64',eligible=False,reason='dangling')
            cp=run('strict-dangling-no-clobber',['--precision','64','-D',wav,'-t','wav',dest_broken,'gain','-3'],2)
            check(dest_broken.is_symlink() and not dest_broken.exists(),
                  'dangling symlink was followed/clobbered')
            checks['path_classification']='PASS'
            # No-output inspection never creates an absent destination.
            no_output=work/'plan-must-not-create.wav'
            plan('no-output-plan',['--precision','64','-D',wav,no_output,'gain','-3'],
                 policy='64',eligible=True)
            check(not no_output.exists(),'--plan unexpectedly created output')
            for bad in ('float64','f64','AUTO',''):
                cp=run('invalid-precision-'+repr(bad),['--precision',bad,wav,work/'invalid.wav'])
                check(cp.returncode!=0 and not (work/'invalid.wav').exists(),
                      f'invalid precision {bad!r} accepted/wrote output')
                checks['invalid_precision_'+repr(bad)]='PASS'
            # Compare actual default / --precision32 / --precision auto
            # output bytes, not merely route labels.
            for suffix,options in (('default',[]),('explicit32',['--precision','32']),
                                   ('explicit_auto',['--precision','auto'])):
                target=work/('legacy-'+suffix+'.wav')
                run('legacy-audio-'+suffix,[*options,'-R','-D',wav,'-b','24',target,'gain','-3'],0)
                commands[-1]['output_sha256']=sha(target)
            hashes=[sha(work/('legacy-'+x+'.wav')) for x in ('default','explicit32','explicit_auto')]
            check(len(set(hashes))==1,f'legacy PCM output changed with policy: {hashes}')
            checks['legacy_pcm_default_32_auto_bit_identical']='PASS'
            dsd_outputs=[]
            for label,policy in (('default',[]),('explicit32',['--precision','32']),
                                 ('explicit-auto',['--precision','auto'])):
                dest=work/('dsd-legacy-'+label+'.wav')
                rpt=work/('dsd-legacy-'+label+'.json')
                argv=['-R','-D',*policy,'--report',rpt,dsd,'-b','24',dest,
                      'dsdpcm','88200']
                run('legacy-dsd-audio-'+label,argv,0)
                check(rpt.exists() and dest.exists(), 'DSD report/audio missing')
                r=json.loads(rpt.read_text())
                # 05B may *offer* the decoder runner even when auto/32 does
                # not select it. Only the executed engine/route is decisive.
                check(r['precision']['actual_pcm_engine']=='sox_sample_t.int32'
                      and r['precision']['actual_route']=='legacy-effects' and
                      r['precision']['binary64_pcm_processing'] is False,
                      'DSD auto/32 execution report falsely identifies native binary64')
                check(r['precision']['requested']==(policy[1] if policy else 'auto'),
                      'report policy does not match CLI request')
                commands[-1]['parsed_report']=r
                commands[-1]['output_sha256']=sha(dest)
                dsd_outputs.append(sha(dest))
            check(len(set(dsd_outputs))==1,
                  'DSD auto / explicit32 outputs or report enabled routes differ')
            checks['legacy_dsd_default_auto_32_audio_and_reports_equal']='PASS'
            # Source PCM -> certified DSD64/128 is native in Phase 06A;
            # auto/32 retain the accepted ordinary effects graph.
            enc=plan('dsd-encoder',['--precision','64','-D',wav,work/'encode.dsf'],policy='64',pcm=True)
            check(enc['encoder_count']>=1,'encoder missing from plan')
            dec=plan('dsd-implicit-decoder',['--precision','64','-D',dsd,'-b','24',output],policy='64')
            check(dec['graph_decoder_count']+dec['input_decoder_count']==1,
                  'decoder count missing')
            checks['decoder_encoder_counts']='PASS'
            # Preserve only exact, proven permutations as role maps. A weighted
            # remix has the same channel count and is NOT a permutation.
            good=plan('pure-channel-role-map',['--precision','64','-D',wav,'-b','24',output,
                       'remix','2','1'],policy='64',eligible=True,steps=['remix'])
            check(good['steps'][0]['native_permutation'] and
                  good['steps'][0]['native_permutation_map']==[1,0],
                  'correct source-order mapping missing')
            checks['pure_role_map_order']='PASS'
            for label,arguments in (('weighted',['1v0.5','2v0.5']),
                                    ('combined',['1,2','1,2'])):
                invalid=plan('nonpermutation-'+label,['--precision','64','-D',wav,
                             '-b','24',output,'remix',*arguments],policy='64',
                             eligible=False,reason='pure output-role permutation')
                check(invalid['steps'][0]['native_permutation'] is False,
                      'weighted channel mixing was certified as a pure map')
                checks['nonpermutation_'+label]='PASS'
            p=plan('role-map-not-terminal',['--precision','64','-D',wav,
                   '-b','24',output,'remix','2','1','gain','-3'],
                   policy='64',eligible=False,reason='terminal output-role mapping')
            checks['role_mapping_must_be_terminal']='PASS'
            for name,op in (('restart','restart'),('newfile','newfile'),('colon',':')):
                p=plan('multiple-effects-chains-'+name,['--precision','64','-D',wav,
                       '-b','24',output,'gain','-3',op,'gain','-6'],policy='64',
                       eligible=False,reason='one effects chain')
                checks['multiple_effects_chains_'+name]='PASS'
            p=plan('pcm64-encoding-not-engine',['--precision','auto','-D',wav,
                   '-e','floating-point','-b','64',output,'gain','-3'],policy='auto')
            check(p['precision']['actual_pcm_engine']=='sox_sample_t.int32',
                  '-b 64 mistakenly selected binary64 graph execution')
            checks['b64_not_processing_precision']='PASS'
            # D-07: explicit auto/32 must never route ordinary PCM through
            # the DSD conversion planner or its post-open equality gate.
            # Compare actual output bytes, not merely successful exit codes.
            pcm_workflows=[
                ('wav-copy',wav,'.wav',[]),
                ('wav-gain',wav,'.wav',['gain','-3']),
                ('wav-rate',wav,'.wav',['rate','48000']),
                ('wav-chain',wav,'.wav',['gain','-3','rate','48000','gain','-1']),
                ('wav-to-aiff',wav,'.aiff',[]),
                ('wav-to-sox',wav,'.sox',[]),
                ('wav-to-aiff-gain',wav,'.aiff',['gain','-3']),
                ('null-synth',None,'.wav',['synth','0.01','sine','440']),
            ]
            if flac_available:
                pcm_workflows.extend([
                    ('wav-to-flac',wav,'.flac',[]),
                    ('wav-to-flac-gain',wav,'.flac',['gain','-3']),
                ])
                pcm_workflows.extend([
                    ('flac-to-wav-'+str(bits),
                     source/'tests/pcm64/fixtures'/flac_name(bits,channels,frames),
                     '.wav',[])
                    for bits,channels,frames in ((16,1,191),(24,2,4973),(32,2,5193))
                ])
            for label,src,extension,effects in pcm_workflows:
                hashes=[]
                for policy in (None,'auto','32'):
                    tag=policy or 'default'
                    dest=work/('compat-'+label+'-'+tag+extension)
                    start=(['-n','-r','44100','-c','2'] if src is None else [src])
                    args=([*(['--precision',policy] if policy else []),
                           '-R','-D',*start,dest,*effects])
                    run('compat-'+label+'-'+tag,args,0)
                    check(dest.is_file() and dest.stat().st_size>0,
                          label+': output missing under '+tag)
                    actual_hash=sha(dest)
                    commands[-1]['output_sha256']=actual_hash
                    hashes.append(actual_hash)
                check(len(set(hashes))==1,
                      label+': default/auto/32 ordinary PCM bytes differ')
                checks['pcm_legacy_precision_'+label]='PASS'
            # Plan-only non-WAV PCM endpoints must remain legitimate legacy
            # routes rather than going through the limited DSD codec table.
            for extension in ('.sox','.aiff'):
                for policy in ('auto','32','64'):
                    dest=work/('pcm-endpoint-'+policy+extension)
                    obj=plan('pcm-nonnative-plan-'+extension+'-'+policy,
                             ['--precision',policy,'-D',wav,dest],
                             policy=policy,eligible=False,
                             reason='built-in WAV handler' if policy=='64' else None)
                    check(obj['precision']['actual_pcm_engine']==
                          ('none' if policy=='64' else 'sox_sample_t.int32') and
                          not dest.exists(),
                          'legacy non-WAV capability plan created output or misidentified engine')
                    checks['legacy_pcm_plan_'+extension+'_'+policy]='PASS'
            # The earlier failing path could remove a pre-existing WAV after
            # the output opened. Test an ordinary successful overwrite and a
            # separate strict64 refusal, not a new no-clobber policy.
            for policy in ('auto','32'):
                dest=work/('pcm-existing-'+policy+'.wav')
                dest.write_bytes(b'prior playable-file sentinel')
                run('legacy-existing-output-'+policy,
                    ['--precision',policy,'-R','-D',wav,dest],0)
                check(dest.is_file() and dest.read_bytes()[:4]==b'RIFF',
                      'ordinary PCM overwrite failed after opening: '+policy)
                commands[-1]['output_sha256']=sha(dest)
                checks['legacy_pcm_existing_output_'+policy]='PASS'
            preserved=work/'strict64-existing.wav'
            preserved.write_bytes(b'pre-existing PCM output must survive strict64 refusal')
            original=sha(preserved)
            refused=run('strict64-existing-output-unsupported-src',
                        ['--precision','64','-R','-D',wav,'-r','48000',preserved],2)
            check(sha(preserved)==original and b'no output created' in refused.stderr,
                  'strict64 unsupported-src refusal altered the existing destination')
            commands[-1]['preserved_destination_sha256']=sha(preserved)
            checks['strict64_src_existing_output_preserved']='PASS'
            # D-08: the built-in WAV writer selects the source's ordinary
            # integer precision when a FLAC input supplies no -b option.
            if flac_available:
                for bits,channels,frames in ((16,1,191),(24,2,4973),(32,2,5193)):
                    src=source/'tests/pcm64/fixtures'/flac_name(bits,channels,frames)
                    for output_bits in (None,bits):
                        label=str(bits)+'-'+('default' if output_bits is None else 'explicit')
                        dest=work/('flac-plan-'+label+'.wav')
                        options=[] if output_bits is None else ['-b',str(output_bits)]
                        for policy in ('auto','32','64'):
                            p64=plan('flac-wav-plan-'+label+'-'+policy,
                                     ['--precision',policy,'-D',src,*options,dest],
                                     policy=policy)
                            reader_eligible=p64['inputs'][0]['pcm64_reader_eligible']
                            check(p64['precision']['graph_eligible'] is reader_eligible,
                                  'native eligibility must follow the actual FLAC reader, not its extension')
                            check(p64['output']['bits_per_sample']==bits and
                                  p64['output']['encoding']==1,
                                  'FLAC source WAV default encoding mismatch: '+label+' '+policy)
                            check(not dest.exists(),'--plan created a WAV output: '+label)
                        run('flac-wav-actual-'+label,['-R','-D',src,*options,dest],0)
                        commands[-1]['output_sha256']=sha(dest)
                        info=run('flac-wav-inspect-'+label,['--i','-b',dest],0)
                        check(int(info.stdout.strip())==bits,
                              'FLAC plan and actual WAV writer differ: '+label)
                        checks['flac_wav_default_plan_'+label]='PASS'
                # Reproduce the reported destructive P08 path with a valid
                # pre-existing WAV, and real FLAC ingress rather than WAV.
                src=source/'tests/pcm64/fixtures'/flac_name(24,2,4973)
                for policy in ('auto','32'):
                    dest=work/('flac-overwrite-'+policy+'.wav')
                    little_wave(dest)
                    prior=sha(dest)
                    run('flac-existing-wav-'+policy,
                        ['--precision',policy,'-R','-D',src,dest],0)
                    check(dest.exists() and dest.read_bytes()[:4]==b'RIFF' and
                          sha(dest)!=prior,
                          'FLAC ingress destroyed or failed to overwrite WAV: '+policy)
                    commands[-1]['previous_destination_sha256']=prior
                    commands[-1]['output_sha256']=sha(dest)
                    checks['flac_existing_pcm_output_'+policy]='PASS'
                strict_flac=work/'strict-native-flac-existing.flac'
                strict_flac.write_bytes(src.read_bytes())
                previous_flac=sha(strict_flac)
                run('strict-native-flac-existing',
                    ['--precision','64','-R','-D',wav,strict_flac],2)
                check(strict_flac.exists() and sha(strict_flac)==previous_flac,
                      'unsupported native FLAC output altered existing file')
                checks['strict64_flac_destination_preserved']='PASS'
                for policy in ('auto','32','64'):
                    dest=work/('pcm-flac-plan-'+policy+'.flac')
                    obj=plan('pcm-flac-plan-'+policy,
                             ['--precision',policy,'-D',wav,dest],
                             policy=policy,eligible=False,
                             reason='built-in WAV handler' if policy=='64' else None)
                    check(obj['precision']['actual_route'] != 'native-binary64' and
                          not dest.exists() and obj['output']['encoding'] != 1,
                          'PCM FLAC plan lied about the endpoint or wrote audio')
                    checks['pcm_flac_plan_'+policy]='PASS'
                # Residual D-08: unsupported FLAC coding/depth requests must
                # describe the actual legacy writer fallback, not the request.
                # Plan never opens its destination. Execute only legacy routes
                # and compare decoded endpoint facts and byte identity.
                fallback_cases=(
                    ('8', ['-b','8'],8),
                    ('16', ['-b','16'],16),
                    ('24', ['-b','24'],24),
                    ('32-fallback', ['-b','32'],24),
                    ('signed-24', ['-e','signed-integer','-b','24'],24),
                    ('float-32-fallback', ['-e','floating-point','-b','32'],24),
                )
                for label,options,expected_bits in fallback_cases:
                    hashes=[]
                    for policy in ('auto','32','64'):
                        dest=work/('flac-effective-plan-'+label+'-'+policy+'.flac')
                        obj=plan('flac-effective-plan-'+label+'-'+policy,
                                 ['--precision',policy,'-R','-D',wav,*options,dest],
                                 policy=policy,eligible=False,
                                 reason='built-in WAV handler' if policy=='64' else None)
                        check(obj['output']['encoding']==5 and
                              obj['output']['bits_per_sample']==expected_bits,
                              'FLAC effective format does not match legacy fallback: '+
                              label+' '+policy+': '+str(obj['output']))
                        check(not dest.exists(),'FLAC plan opened output: '+label+' '+policy)
                    for policy in ('default','auto','32'):
                        dest=work/('flac-effective-run-'+label+'-'+policy+'.flac')
                        args=([*(['--precision',policy] if policy!='default' else []),
                               '-R','-D',wav,*options,dest])
                        run('flac-effective-run-'+label+'-'+policy,args,0)
                        check(dest.is_file(),'FLAC output missing: '+label+' '+policy)
                        digest=sha(dest);hashes.append(digest)
                        commands[-1]['output_sha256']=digest
                        depth=run('flac-effective-depth-'+label+'-'+policy,
                                  ['--i','-b',dest],0)
                        coding=run('flac-effective-codec-'+label+'-'+policy,
                                   ['--i','-e',dest],0)
                        check(depth.stdout.strip()==str(expected_bits).encode() and
                              coding.stdout.strip()==b'FLAC',
                              'FLAC writer disagrees with reported format: '+label+' '+policy)
                    check(len(set(hashes))==1,
                          'FLAC audio differs between default/auto/32: '+label)
                    checks['flac_effective_output_'+label]='PASS'
                gates['d08_flac_writer_fallback']='PASS'
            else:
                gates['d07_d08_flac_topologies']='NOT_RUN: no FLAC reader/writer in this build'
            # The Phase05A pcm-identity suite now exercises retained-descriptor
            # commits, symlink/alias/stdout and post-write report outcomes. Do
            # not relabel the old Phase04 placeholders as completed test gates.
            gates['phase05a_native_descriptor_coverage']='SEE pcm-identity receipt: retained descriptor and alias scenarios'
            gates['phase05a_native_report_coverage']='SEE pcm-identity receipt: plan/report/observed bytes'
            gates['legacy_pcm_byte_compatibility']='PASS'
            gates['strict_static_refusals_and_sentinels']='PASS'
        status='PASS_WITH_NOT_RUN' if any(str(x).startswith('NOT_RUN') for x in gates.values()) else 'PASS'
        result={'suite':'routing','status':status,'source_git_commit':None,
                'checks':checks,'gate_execution':gates,'commands':commands,
                'binary_sha256':sha(sox),'probe_sha256':sha(probe),
                'source_and_binary_sha256':{
                    **{str(p.relative_to(source)):sha(p) for p in
                       (source/'src/dsd_plan.c',source/'src/sox_ng.c',
                        source/'src/pcm_f64_io.c',source/'src/formats.c',
                        source/'src/wav.c',source/'tests/pcm64/routing.py')},
                    'src/sox':sha(sox),'test/pcm64_wav_probe':sha(probe)},
                'executed_binary_sha256':{str(sox):sha(sox),str(probe):sha(probe)},
                'runtime_libraries':executable_libraries(sox),
                'host':platform.platform(),'python':sys.version,
                'test_count':len(checks),'command_count':len(commands),
                'native_probe_capabilities':capabilities}
        try:
            commit=subprocess.run(['git','-C',str(source),'rev-parse','HEAD'],
                capture_output=True,text=True,timeout=5)
            if commit.returncode==0:result['source_git_commit']=commit.stdout.strip()
        except (OSError,subprocess.TimeoutExpired): pass
        receipt.write_text(json.dumps(result,indent=2,sort_keys=True)+'\n')
        print(status,'routing',len(checks),'checks',len(commands),'commands')
        return 0
    except Exception as e:
        receipt.write_text(json.dumps({'suite':'routing','status':'FAIL',
            'error':f'{type(e).__name__}: {e}','checks':checks,
            'gate_execution':gates,'commands':commands},indent=2)+'\n')
        print('FAIL routing:',type(e).__name__,str(e),file=sys.stderr)
        return 1

if __name__=='__main__':sys.exit(main())
