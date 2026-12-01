#!/usr/bin/env python3
"""Paired pinned-worker lifecycle diagnostic; no changes to the R16 scheduler."""
import argparse
import json
import os
from pathlib import Path
import platform
import subprocess

from benchmark_sdm12_integration import cpu_list, digest, summary, write_atomic


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--gcc-unit', required=True, type=Path)
    ap.add_argument('--clang-unit', required=True, type=Path)
    ap.add_argument('--cpus', required=True, type=cpu_list, help='exactly four distinct physical cores, e.g. 8-11')
    ap.add_argument('--out', required=True, type=Path)
    ap.add_argument('--trials', type=int, default=7)
    ap.add_argument('--blocks', type=int, default=87)
    ap.add_argument('--idle-blocks', type=int, default=1000)
    a = ap.parse_args()
    old = os.sched_getaffinity(0)
    if len(a.cpus) != 4 or not set(a.cpus) <= old:
        ap.error('select exactly four permitted CPUs')
    topo = {c: Path(f'/sys/devices/system/cpu/cpu{c}/topology/thread_siblings_list').read_text().strip() for c in a.cpus}
    if len(set(topo.values())) != 4:
        ap.error('CPUs must be on four distinct physical cores')
    if a.trials < 3 or min(a.blocks, a.idle_blocks) < 1 or max(a.blocks, a.idle_blocks) > 1000000:
        ap.error('require at least three trials and 1-1000000 blocks')
    units = {k: p.resolve(strict=True) for k, p in [('gcc', a.gcc_unit), ('clang', a.clang_unit)]}
    if digest(units['gcc']) == digest(units['clang']):
        ap.error('provide two different compiler builds')
    env = dict(os.environ)
    env.pop('SOX_DSD_SDM12_BACKEND', None)
    data = dict(scope='actual native full-block calls versus idle pinned pthread lifecycle; join includes residual worker computation in actual mode',
                host=platform.uname()._asdict(), cpus=a.cpus, topology=topo,
                binaries={k: dict(path=str(p), sha256=digest(p)) for k,p in units.items()},
                trials=a.trials, actual_blocks=a.blocks, idle_blocks=a.idle_blocks, rows=[], complete=False)
    modes = [(k, mode, w) for k in units for mode in ('actual','idle') for w in range(4)]
    a.out.parent.mkdir(parents=True, exist_ok=True)
    try:
        os.sched_setaffinity(0, set(a.cpus))
        for t in range(a.trials):
            n = t % len(modes)
            order = modes[n:]+modes[:n]
            if t % 2:
                order.reverse()
            for k, mode, w in order:
                blocks = a.blocks if mode == 'actual' else a.idle_blocks
                p = subprocess.run([str(units[k]), mode, str(w), str(blocks)], text=True, capture_output=True, env=env)
                try:
                    r = json.loads(p.stdout)
                except ValueError:
                    r = dict(stdout=p.stdout)
                r.update(build=k, trial=t, returncode=p.returncode, stderr=p.stderr)
                data['rows'].append(r)
                write_atomic(a.out, data)
                if (p.returncode or r.get('mode') != mode or r.get('blocks') != blocks or
                    r.get('workers_min') != w or r.get('workers_max') != w or
                    r.get('eligible_calls') != blocks or r.get('creates') != blocks*w or
                    r.get('joins') != blocks*w or r.get('backend') != ('avx512-r16-full' if mode == 'actual' else 'idle-control')):
                    raise RuntimeError(f'worker instrumentation failed or shortfall: {r}')
        data['summaries'] = []
        for k, mode, w in modes:
            rows = [r for r in data['rows'] if r['build']==k and r['mode']==mode and r['workers_requested']==w]
            row = dict(build=k, mode=mode, workers=w,
                       startup_ns_per_block=summary([r['startup_ns_per_block'] for r in rows]),
                       join_ns_per_block=summary([r['join_ns_per_block'] for r in rows]),
                       startup_plus_join_ns_per_block=summary([(r['startup_ns']+r['join_ns'])/r['blocks'] for r in rows]),
                       wall_ns_per_block=summary([r['wall_ns']/r['blocks'] for r in rows]))
            data['summaries'].append(row)
        data['complete'] = True
        write_atomic(a.out, data)
        print(json.dumps(data['summaries'], indent=2))
    finally:
        os.sched_setaffinity(0, old)
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
