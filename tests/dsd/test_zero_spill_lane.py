#!/usr/bin/env python3
"""OI-W2-02 phase 2: the zero-spill reference lane.

1. Admission: every DSD-input route below opens the lane, and each effect
   gets its documented class (dsd_lane.c). A supported effect that runs
   unpaired is a failure; the owner-accepted unpaired effects (OI-W2-04) must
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
# Owner G3: the existing unpaired class and report are intentional.
UNPAIRED = [
    ('silence', ['silence', '1', '0.001', '1%']),
    ('vad', ['vad']),
    ('tempo', ['tempo', '1.1']),
    ('pitch', ['pitch', '100']),
    ('splice', ['splice', '0.08,0.005,0.005']),
    ('bend', ['bend', '0.01,100,0.12']),
    ('noisered', ['noisered', 'PROFILE', '0.2']),
    ('dolbyb', ['rate', '44100', 'dolbyb']),
    ('speexdsp', ['rate', '16000', 'speexdsp']),
    ('ladspa', ['ladspa', '-r', 'PLUGIN']),
    ('softvol', ['softvol', '0.8']),
    ('synth', ['synth', '0.1', 'sine', '1000']),
    ('flanger-unbounded', ['flanger', '1', '2', '100']),
    ('mcompand-multiband', ['mcompand', '0.005,0.01 -60,-60,0,-10',
                          '1000', '0.005,0.01 -60,-60,0,-10']),
    ('mcompand-delayed', ['mcompand', '0.005,0.01 -60,-60,0,-10 0 -90 0.01']),
    ('dither-s', ['rate', '44100', 'dither', '-s']),
    ('dither-f', ['rate', '44100', 'dither', '-f', 'lipshitz']),
    ('dither-a', ['rate', '44100', 'dither', '-a']),
]
# The plugin is an ordinary identity transform. It tests the loaded
# external-effect lane, not any installed or user-configured plugin.
LADSPA_FIXTURE = r"""
#include <ladspa.h>
#include <stdlib.h>
typedef struct { LADSPA_Data *in, *out; } State;
static LADSPA_Handle instantiate(const LADSPA_Descriptor *d, unsigned long rate)
{ (void)d; (void)rate; return calloc(1,sizeof(State)); }
static void connect(LADSPA_Handle h,unsigned long p,LADSPA_Data *data)
{ State *s=h; if(p==0)s->in=data;else s->out=data; }
static void run(LADSPA_Handle h,unsigned long n)
{ State *s=h; for(unsigned long i=0;i<n;++i)s->out[i]=s->in[i]; }
static void cleanup(LADSPA_Handle h) { free(h); }
static const LADSPA_PortDescriptor ports[]={
  LADSPA_PORT_INPUT|LADSPA_PORT_AUDIO,LADSPA_PORT_OUTPUT|LADSPA_PORT_AUDIO};
static const char * const names[]={"Input","Output"};
static const LADSPA_PortRangeHint hints[2]={{0,0,0},{0,0,0}};
static const LADSPA_Descriptor desc={
  .UniqueID=41001,.Label="identity",.Name="Test identity",
  .Maker="SoX DSD test",.Copyright="none",.PortCount=2,
  .PortDescriptors=ports,.PortNames=names,.PortRangeHints=hints,
  .instantiate=instantiate,.connect_port=connect,.run=run,.cleanup=cleanup};
const LADSPA_Descriptor *ladspa_descriptor(unsigned long i)
{ return i?NULL:&desc; }
"""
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
    p.add_argument('--sdm-probe', type=Path, help='native-clock direct library lane probe')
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
        help_text=subprocess.run([sox,'--help'],env=env,check=True,capture_output=True,text=True).stdout
        available=set(re.search(r'^EFFECTS: (.*)$',help_text,re.M)[1].split())
        profile=root/'noise.prof'
        subprocess.run([sox,str(wav),'-n','noiseprof',str(profile)],env=env,check=True,capture_output=True)
        plugin=root/'identity.so'
        if 'ladspa' in available:
            c=root/'identity.c'
            c.write_text(LADSPA_FIXTURE)
            subprocess.run([os.environ.get('CC','cc'),'-shared','-fPIC','-I',
                            str(Path(__file__).resolve().parents[2]/'src'),str(c),'-o',str(plugin)],
                           check=True,capture_output=True)
        for name, fx in UNPAIRED:
            effect=name.split('-')[0]
            if effect not in available:
                print(f'UNRUN optional unpaired effect {name}: not built')
                continue
            out = root / f'{name}.raw'
            fmt = ['-t', 'raw', '-e', 'signed', '-b', '16', 'OUT'] if effect=='dither' else PCM
            fx=[str(profile) if x=='PROFILE' else str(plugin) if x=='PLUGIN' else x for x in fx]
            if effect=='ladspa': fx+=['identity']
            r = run(sox, [str(src)] + [str(out) if x == 'OUT' else x for x in fmt] + fx, env)
            text, found = classes(r.stderr)
            checked += 1
            if name=='mcompand-delayed':
                # The inner effect currently refuses nonzero delay during
                # flow. The class and report must precede that refusal.
                if r.returncode!=1 or 'using a compander delay is currently not supported' not in text:
                    failures.append(f'{name}: expected existing delay refusal, got {r.returncode}')
            elif r.returncode:
                failures.append(f'{name}: exit {r.returncode}: {text.strip().splitlines()[-3:]}')
            if f'{effect} unpaired' not in found or f'{effect} is not paired' not in text:
                failures.append(f'{name}: missing unpaired class/report; found {sorted(found)}')
        if a.sdm_probe:
            r=subprocess.run([str(a.sdm_probe.resolve())],env=env,capture_output=True)
            text,found=classes(r.stderr)
            checked+=1
            if r.returncode or 'sdm unpaired' not in found or 'sdm is not paired' not in text:
                failures.append(f'sdm: native-clock lane probe failed: {text}')
        else:
            print('UNRUN sdm direct native-clock lane probe: use check-dsd-zero-spill-lane')
    for f in failures:
        print('FAIL', f)
    print(f'{"FAIL" if failures else "PASS"}: {checked} lane runs, {len(failures)} failures')
    return 1 if failures else 0


if __name__ == '__main__':
    raise SystemExit(main())
