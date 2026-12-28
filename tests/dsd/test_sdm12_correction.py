#!/usr/bin/env python3
"""E3-E8: serial allocation, affinity diagnostics and metadata regression.

--observe records the same probes against the accepted pre-correction binary.
It deliberately does not treat the old behavior as a passing regression test.
"""
import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile
from unittest.mock import patch
import wave

# Also works under python -I, which does not add the script directory.
sys.path.insert(0, str(Path(__file__).resolve().parent))
from benchmark_sdm12_integration import binary_linkage  # noqa: E402


def require(condition, evidence):
    if not condition:
        raise AssertionError(evidence)


def metadata_test():
    """A foreign loader can make system ldd fail despite valid ELF metadata."""
    program = '[Requesting program interpreter: /nix/store/glibc/lib/ld-linux-x86-64.so.2]'
    dynamic = (' 0x0001 (NEEDED) Shared library: [libomp.so]\n'
               ' 0x001d (RUNPATH) Library runpath: [/nix/store/libomp/lib]\n')
    replies = [subprocess.CompletedProcess([], 0, program, ''),
               subprocess.CompletedProcess([], 0, dynamic, ''),
               subprocess.CompletedProcess([], 1, '', 'foreign loader error')]
    with patch('benchmark_sdm12_integration.subprocess.run', side_effect=replies):
        facts = binary_linkage(Path('/test/sox'))
    require(facts['program_interpreter'] == '/nix/store/glibc/lib/ld-linux-x86-64.so.2' and
            facts['dt_needed'] == ['libomp.so'] and facts['runpath'] == ['/nix/store/libomp/lib'] and
            facts['ldd_returncode'] == 1 and facts['ldd_stderr'] == 'foreign loader error', facts)
    with patch('benchmark_sdm12_integration.subprocess.run',
               side_effect=[*replies[:2], FileNotFoundError('ldd absent')]):
        absent = binary_linkage(Path('/test/sox'))
    require(absent['ldd_returncode'] is None and absent['dt_needed'] == ['libomp.so'], absent)
    return facts


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--sox', type=Path, required=True)
    ap.add_argument('--out', type=Path)
    ap.add_argument('--observe', action='store_true')
    ap.add_argument('--openmp', choices=('yes', 'no'),
                    help='whether the build has OpenMP channel flows (make passes it from configure); '
                         'default: infer from the binary\'s DT_NEEDED OpenMP runtime')
    a = ap.parse_args()
    results = {'observe_only': a.observe, 'linkage_mock': metadata_test()}
    exe = a.sox.resolve(strict=True)
    # --help lists --multi-threaded even without OpenMP, so it cannot tell.
    if a.openmp:
        openmp, openmp_source = a.openmp == 'yes', 'argument'
    else:
        needed = binary_linkage(exe)['dt_needed']
        openmp = any(re.match(r'lib(g|i)?omp', lib) for lib in needed)
        openmp_source = 'dt_needed'
    results['openmp'] = {'enabled': openmp, 'source': openmp_source}
    env = {**os.environ, 'OMP_NUM_THREADS': '2', 'OMP_DYNAMIC': 'FALSE',
           'OMP_PROC_BIND': 'FALSE', 'OMP_WAIT_POLICY': 'PASSIVE'}
    for name in ('OMP_PLACES', 'GOMP_CPU_AFFINITY', 'KMP_AFFINITY', 'SOX_DSD_SDM12_BACKEND'):
        env.pop(name, None)
    with tempfile.TemporaryDirectory(prefix='sdm12-e-round-') as tmp:
        d = Path(tmp)
        inp = d/'st.wav'
        with wave.open(str(inp), 'wb') as f:
            f.setnchannels(2); f.setsampwidth(2); f.setframerate(44100)
            f.writeframes(b''.join(struct.pack('<hh', round(14000*math.sin(2*math.pi*997*i/44100)),
                                                round(9000*math.sin(2*math.pi*1531*i/44100)))
                                   for i in range(2051)))

        def run(*args, cpus=None, extra=None, ok=True):
            p = subprocess.run([str(exe), *map(str, args)], capture_output=True, text=True,
                               timeout=120, env={**env, **(extra or {})},
                               preexec_fn=(lambda: os.sched_setaffinity(0, cpus)) if cpus is not None else None)
            require((p.returncode == 0) == ok, (args, p.returncode, p.stderr))
            return p

        def encode(label, opts, cpus=None, extra=None):
            out, report = d/f'{label}.dsf', d/f'{label}.json'
            p = run(*opts, '--report', report, inp, '-r', 'dsd64', out, cpus=cpus, extra=extra)
            j = json.loads(report.read_text())
            require(j['status'] == 'complete', j)
            rows = j['processing']['encoder']
            require(len(rows) == 2, rows)
            warnings = re.findall(r'SDM-12 channel (\d+): workers requested (\d+), effective (\d+) '
                                  r'\(minimum over eligible calls\): ([^\n]+)', p.stderr)
            result = dict(sha256=hashlib.sha256(out.read_bytes()).hexdigest(),
                          stderr=p.stderr, warnings=warnings, rows=rows)
            results[label] = result
            return result

        flags = ('--encode', 'sdm12')
        ref = encode('zero', (*flags, '--sdm12-workers', 0))
        legacy = encode('legacy-default', ())
        # Explicit zero workers, regardless of host backend, cannot warn.
        require(not ref['warnings'], ref)
        plans = {}
        for rate, exact in ((64, 'encode.mastering.v3.dsd64'), (128, 'encode.mastering.v3.dsd128'),
                            (256, 'encode.mastering.v4.dsd256'), (512, 'encode.mastering.v3.dsd512'),
                            (1024, 'encode.mastering.v2.dsd1024')):
            for selector in ('omitted', 'mastering', 'default', exact) + (('sdm8',) if rate <= 128 else ()):
                opts = () if selector == 'omitted' else ('--encode', selector)
                j = json.loads(run('--plan', *opts, inp, '-r', f'dsd{rate}', d/'p.dsf').stdout)
                plans[f'{rate}/{selector}'] = j
                if not a.observe:
                    require(j['policy']['encode'] == ('sdm8' if selector == 'sdm8' else 'mastering'), j)
                    require(j['encoder']['id'] == exact, j)
        plan = json.loads(run('--plan', *flags, inp, '-r', 'dsd64', d/'p.dsf').stdout)
        plans['64/sdm12'] = plan
        results['plans'] = plans
        if not a.observe:
            require(plan['policy']['encode'] == 'sdm12' and plan['encoder']['qualified'] is False, plan)
            for row in ref['rows']:
                require(row['qualified'] is False and
                        row['sdm12_release_qualification'] == plan['encoder']['sdm12_release_qualification'] and
                        row['coefficient_certificate_scope'] == 'shared-pcmdsd-front-end' and
                        row['coefficient_certificate_sha256'] == plan['encoder']['certificate_sha256'], row)
            for row in legacy['rows']:
                require(not {'qualified', 'sdm12_release_qualification', 'coefficient_certificate_scope'} & row.keys(), row)
                require(len(row['coefficient_certificate_sha256']) == 64, row)
        error = run('--encode', ok=False).stderr
        helps = {flag: run(*flag.split()).stdout for flag in ('--help', '--help-dsd', '--help-effect pcmdsd')}
        results['help'] = {'bare_error': error, **helps}
        run('--dsd-encode', 'sdm12', inp, '-r', 'dsd64', d/'invalid.dsf', ok=False)
        if not a.observe:
            choices = error.split('choose ', 1)[1].strip().split(', ')
            names = [v for v in choices if '.' not in v]
            expected = '|'.join(names + ['encode.mastering.v1.dsd256', 'encode.mastering.v2.dsd512', 'encode.<profile>.vN.dsdNNN'])
            require(all(expected in v for v in helps.values()), (expected, helps))

        cpus = []
        skip = None
        if not hasattr(os, 'sched_getaffinity'):
            skip = 'no Linux affinity interface'
        else:
            seen = set()
            try:
                for cpu in sorted(os.sched_getaffinity(0)):
                    siblings = Path(f'/sys/devices/system/cpu/cpu{cpu}/topology/thread_siblings_list').read_text().strip()
                    if siblings not in seen:
                        seen.add(siblings); cpus.append(cpu)
            except OSError as exc:
                skip = f'physical-core topology unavailable: {exc}'
            if not skip and len(cpus) < 4:
                skip = 'fewer than four permitted physical cores'
        if not skip and any(r['sdm_kernel_actual'] != 'avx512-r16-full' for r in ref['rows']):
            skip = 'AVX-512 full speculative backend unavailable'
        if skip:
            print('SKIP four-core allocation/binding tests:', skip)
            results['four_core_skip'] = skip
        else:
            mask = set(cpus[:4]); results['four_core_mask'] = sorted(mask)
            for mode in ('single-threaded', 'multi-threaded'):
                # Use explicit serial flag AND omission to protect the default.
                for name, mode_opts in ((mode, ('--'+mode,)), *((('omitted', ()),) if mode == 'single-threaded' else ())):
                    r = encode(name, (*mode_opts, *flags), mask)
                    require(r['sha256'] == ref['sha256'], (name, 'packed output changed'))
                    if not a.observe:
                        want = 1 if name == 'multi-threaded' else 3
                        if name == 'multi-threaded' and not openmp:
                            print('SKIP partial shortfall: no OpenMP channel-flow support')
                            results['parallel_skip'] = 'no OpenMP channel-flow support'
                            continue
                        require(all(x['sdm12_workers_requested'] == 3 and x['sdm12_workers_min'] == want and
                                    x['sdm12_workers_max'] == want and int(x['sdm12_worker_calls']) > 0
                                    for x in r['rows']), (name, r))
                        if want == 3:
                            require(not r['warnings'], (name, r))
                        else:
                            require(sorted((int(c), int(q), int(e)) for c,q,e,_ in r['warnings']) == [(1,3,1),(2,3,1)] and
                                    all('creator-thread affinity permits too few physical cores per concurrent channel' in cause
                                        and 'encoding continues' in cause for _,_,_,cause in r['warnings']), r)
                bound = encode('bound-'+mode, ('--'+mode, *flags), mask,
                               {'OMP_PROC_BIND': 'TRUE', 'OMP_PLACES': 'cores'})
                require(bound['sha256'] == ref['sha256'], (mode, 'binding changed packed output'))
                if not a.observe:
                    mins = [x['sdm12_workers_min'] for x in bound['rows']]
                    affected = [v for v in mins if v < 3]
                    require(len(bound['warnings']) == len(affected), bound)
                    require(len({c for c,_,_,_ in bound['warnings']}) == len(affected), bound)
                    require(sorted(int(e) for _,_,e,_ in bound['warnings']) == sorted(affected), bound)
                    for _,q,_,cause in bound['warnings']:
                        require(int(q) == 3 and 'affinity' in cause and 'OpenMP binding' in cause and
                                'encoding continues' in cause, cause)
                    if not affected:
                        print('SKIP binding-cause observation in', mode, ': runtime did not narrow allocation')
                        results['binding_skip-'+mode] = 'runtime did not narrow allocation'
    if a.out:
        a.out.write_text(json.dumps(results, indent=2)+'\n')
    print('OBSERVED pre-correction behavior' if a.observe else 'PASS E3-E8 allocation, affinity, plan/report and help regressions')


if __name__ == '__main__':
    main()
