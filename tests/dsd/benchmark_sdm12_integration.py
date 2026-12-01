#!/usr/bin/env python3
"""Target-host stereo WAV -> DSF benchmark; not native R16 admission."""
import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import platform
import resource
import re
import statistics
import struct
import subprocess
import tempfile
import time
import wave


def cpu_list(text):
    """Linux CPU lists such as 8-11,16-19; reject duplicates."""
    cpus = []
    for part in text.split(','):
        ends = [int(x) for x in part.split('-')]
        if len(ends) == 1:
            cpus.append(ends[0])
        elif len(ends) == 2 and ends[0] <= ends[1]:
            cpus.extend(range(ends[0], ends[1]+1))
        else:
            raise argparse.ArgumentTypeError('invalid CPU list')
    if not cpus or min(cpus) < 0 or len(set(cpus)) != len(cpus):
        raise argparse.ArgumentTypeError('CPU list must be nonempty, nonnegative and unique')
    return sorted(cpus)


def digest(path):
    with path.open('rb') as f:
        return hashlib.file_digest(f, 'sha256').hexdigest()


def summary(values):
    return dict(median=statistics.median(values), minimum=min(values), maximum=max(values),
                range=max(values)-min(values))


def write_atomic(path, data):
    tmp = path.with_suffix(path.suffix+'.tmp')
    tmp.write_text(json.dumps(data, indent=2)+'\n')
    tmp.replace(path)


def binary_linkage(path):
    """ELF metadata is authoritative even when the system ldd cannot load it."""
    env = {**os.environ, 'LC_ALL': 'C'}
    program = subprocess.run(['readelf', '-lW', str(path)], capture_output=True, text=True, check=True, env=env).stdout
    dynamic = subprocess.run(['readelf', '-dW', str(path)], capture_output=True, text=True, check=True, env=env).stdout
    interpreter = re.search(r'\[Requesting program interpreter: ([^\]]+)\]', program)
    tags = {tag: re.findall(r'\(' + tag + r'\)[^\n]*?\[([^\]]*)\]', dynamic)
            for tag in ('NEEDED', 'RUNPATH', 'RPATH')}
    try:
        p = subprocess.run(['ldd', str(path)], capture_output=True, text=True, check=False)
        ldd = dict(ldd=p.stdout, ldd_stderr=p.stderr, ldd_returncode=p.returncode)
    except OSError as exc:
        ldd = dict(ldd='', ldd_stderr=str(exc), ldd_returncode=None)
    return dict(program_interpreter=interpreter.group(1) if interpreter else None,
                dt_needed=tags['NEEDED'], runpath=tags['RUNPATH'], rpath=tags['RPATH'], **ldd)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--gcc-sox', type=Path, required=True)
    ap.add_argument('--clang-sox', type=Path, required=True)
    ap.add_argument('--cpus', type=cpu_list, required=True,
                    help='eight or more distinct permitted physical cores, e.g. 0-7')
    ap.add_argument('--out', type=Path, required=True)
    ap.add_argument('--seconds', type=int, default=4)
    ap.add_argument('--trials', type=int, default=7)
    a = ap.parse_args()
    if a.seconds < 1 or a.trials < 3:
        ap.error('require at least one second and three trials')
    original = os.sched_getaffinity(0)
    if not set(a.cpus) <= original:
        ap.error('requested CPUs are outside the current affinity mask')
    topology = {c: Path(f'/sys/devices/system/cpu/cpu{c}/topology/thread_siblings_list').read_text().strip()
                for c in a.cpus}
    if len(set(topology.values())) != len(a.cpus) or len(a.cpus) < 8:
        ap.error('select at least eight distinct physical cores (no SMT siblings)')
    binaries = {'gcc': a.gcc_sox.resolve(strict=True), 'clang': a.clang_sox.resolve(strict=True)}
    if digest(binaries['gcc']) == digest(binaries['clang']):
        ap.error('both paths refer to identical binaries')
    env = {**os.environ, 'OMP_NUM_THREADS':'2', 'OMP_DYNAMIC':'FALSE',
           'OMP_PROC_BIND':'FALSE', 'OMP_WAIT_POLICY':'PASSIVE'}
    for name in ('SOX_DSD_SDM12_BACKEND', 'GOMP_CPU_AFFINITY', 'KMP_AFFINITY', 'OMP_PLACES'):
        env.pop(name, None)
    links = {k: binary_linkage(v) for k, v in binaries.items()}
    if not all(any(lib.startswith(prefix) for lib in links[k]['dt_needed'])
               for k, prefix in (('gcc', 'libgomp.so'), ('clang', 'libomp.so'))):
        ap.error('expected GCC libgomp and Clang libomp DT_NEEDED entries; verify the build recipe')
    fs = 44100
    n = fs*a.seconds
    data = dict(scope='end-to-end stereo WAV to DSF: SRC, FIR, modulation, packing, I/O and process lifecycle',
                host=platform.uname()._asdict(),
                cpu_model=next((v.split(':',1)[1].strip() for v in Path('/proc/cpuinfo').read_text().splitlines() if v.startswith('model name')),None),
                affinity=a.cpus, physical_topology=topology,
                cpu_quota=Path('/sys/fs/cgroup/cpu.max').read_text().strip() if Path('/sys/fs/cgroup/cpu.max').exists() else None,
                builds={k: dict(binary=str(v), sha256=digest(v), **links[k],
                                version=subprocess.run([str(v),'--version'], capture_output=True, text=True, check=True).stdout.strip())
                        for k,v in binaries.items()},
                openmp_environment={k:env[k] for k in ('OMP_NUM_THREADS','OMP_DYNAMIC','OMP_PROC_BIND','OMP_WAIT_POLICY')},
                audio_seconds=a.seconds, trials=a.trials, rows=[], complete=False)
    a.out.parent.mkdir(parents=True, exist_ok=True)
    modes = [(build,mode,w) for build in binaries for mode in ('serial','parallel') for w in (0,1,2,3,'default')]
    results = {key:[] for key in modes}
    expected = {}
    try:
        os.sched_setaffinity(0, set(a.cpus))
        with tempfile.TemporaryDirectory(prefix='sdm12-bench-') as tmp:
            d = Path(tmp); inp = d/'stereo.wav'
            with wave.open(str(inp),'wb') as f:
                f.setnchannels(2); f.setsampwidth(2); f.setframerate(fs)
                f.writeframes(b''.join(struct.pack('<hh',round(32767*.85*math.sin(2*math.pi*997*i/fs)),round(32767*.75*math.sin(2*math.pi*1531*i/fs))) for i in range(n)))
            data['input_sha256'] = digest(inp)
            write_atomic(a.out,data)
            # Alternate build/mode order across repetitions. Do not select a
            # best trial or hide shortfalls. Modes must agree within a build.
            # Cross-compiler front-end arithmetic is outside the R16 contract.
            for trial in range(a.trials):
                offset = trial % len(modes)
                order = modes[offset:]+modes[:offset]
                if trial % 2: order.reverse()
                for build,mode,w in order:
                    out=d/'out.dsf'; report=d/'out.json'
                    out.unlink(missing_ok=True); report.unlink(missing_ok=True)
                    requested=3 if w=='default' else w
                    args=[str(binaries[build]),'--single-threaded' if mode=='serial' else '--multi-threaded','--encode','sdm12']
                    if w!='default': args += ['--sdm12-workers',str(w)]
                    args += ['--report',str(report),str(inp),'-r','dsd64',str(out)]
                    r0=resource.getrusage(resource.RUSAGE_CHILDREN); load=os.getloadavg(); t=time.monotonic_ns()
                    p=subprocess.run(args,capture_output=True,text=True,env=env)
                    if p.returncode:
                        data['error']=dict(build=build, mode=mode, workers=w, trial=trial, returncode=p.returncode, stderr=p.stderr)
                        write_atomic(a.out,data)
                        raise RuntimeError(f'encode failed: {data["error"]}')
                    elapsed=(time.monotonic_ns()-t)/1e9; r1=resource.getrusage(resource.RUSAGE_CHILDREN)
                    cpu=r1.ru_utime+r1.ru_stime-r0.ru_utime-r0.ru_stime
                    j=json.loads(report.read_text())
                    if j['status']!='complete' or int(j['output']['native_completed_frames'])!=2822400*a.seconds:
                        raise RuntimeError('incomplete encode')
                    h=digest(out)
                    if build in expected and expected[build]!=h:
                        data['error']=dict(build=build, mode=mode, workers=w, trial=trial, expected_sha256=expected[build], actual_sha256=h)
                        write_atomic(a.out,data)
                        raise RuntimeError('nonidentical output between configurations within one compiler build')
                    expected[build]=h; enc=j['processing']['encoder']
                    if len(enc)!=2 or any(e['sdm12_status']!=0 or e['sdm12_workers_requested']!=requested or int(e['sdm12_worker_calls'])==0 for e in enc):
                        raise RuntimeError(f'invalid encoder receipts: {enc}')
                    effective=[{k:e[k] for k in ('sdm12_workers_requested','sdm12_workers_min','sdm12_workers_max','sdm12_worker_calls','sdm_kernel_actual')} for e in enc]
                    full=all(e['sdm_kernel_actual']=='avx512-r16-full' for e in enc)
                    shortfall=any(e['sdm12_workers_min']<requested for e in enc)
                    row=dict(trial=trial,build=build,mode=mode,worker_option=w,requested_workers_per_channel=requested,
                             wall_seconds=elapsed,cpu_seconds=cpu,real_time_multiple=a.seconds/elapsed,
                             packed_file_sha256=h,workers=effective,full_backend=full,worker_shortfall=shortfall,
                             load_before=load,load_after=os.getloadavg(),stderr=p.stderr)
                    data['rows'].append(row); results[(build,mode,w)].append(row)
                    write_atomic(a.out,data)
                    print(build,mode,w,trial,round(elapsed,3),round(cpu,3),flush=True)
        data['summaries']=[dict(build=build,mode=mode,worker_option=w,
              wall_seconds=summary([r['wall_seconds'] for r in rows]),
              cpu_seconds=summary([r['cpu_seconds'] for r in rows]),
              wall_seconds_per_audio_second=summary([r['wall_seconds']/a.seconds for r in rows]),
              real_time_multiple=summary([r['real_time_multiple'] for r in rows]),
              cpu_seconds_per_audio_second=summary([r['cpu_seconds']/a.seconds for r in rows]),
              full_workers_all_trials=all(r['full_backend'] and not r['worker_shortfall'] for r in rows))
              for (build,mode,w),rows in results.items()]
        data['complete']=True
        data['output_sha256_by_build']=expected
        data['cross_build_output_identical']=len(set(expected.values()))==1
        data['all_requested_worker_counts_observed']=all(r['full_backend'] and not r['worker_shortfall'] for r in data['rows'])
        write_atomic(a.out,data)
        print(json.dumps(data['summaries'],indent=2))
        return 0 if data['all_requested_worker_counts_observed'] else 2
    finally:
        os.sched_setaffinity(0,original)


if __name__=='__main__':
    raise SystemExit(main())
