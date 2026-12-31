#!/usr/bin/env python3
"""Owner check on a real machine: DSD threads under real CPU masks.

    check_worker_topology.py --sox SOX [--seconds 2]

The binary64 worker team sets no affinity and reads no topology; it only
follows --multi-threaded, OMP_NUM_THREADS and the CPU mask. The SDM-7 and
SDM-12 speculative workers do bind themselves to physical cores. For masks
of one CPU, two threads of one core, 2, 4 and 8 cores (one CPU each) and all
CPUs, every output must equal the serial one, the team must have the size
that the mask allows, and the number of effective speculative workers is
printed. No root, no changes to the system. Uses only synthetic input."""
import argparse, hashlib, os, pathlib, re, subprocess, sys, tempfile


def cores():
    seen = {}
    for cpu in sorted(os.sched_getaffinity(0)):
        d = pathlib.Path(f'/sys/devices/system/cpu/cpu{cpu}/topology')
        try:
            key = (d / 'physical_package_id').read_text(), (d / 'core_id').read_text()
        except OSError:
            key = 'cpu', cpu
        seen.setdefault(key, []).append(cpu)
    return list(seen.values())


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--sox', type=pathlib.Path, required=True)
    p.add_argument('--seconds', type=float, default=2)
    a = p.parse_args()
    topology = cores()
    print(f'{len(topology)} cores, {sum(map(len, topology))} CPUs in the mask')
    masks = {'one CPU': topology[0][:1]}
    if len(topology[0]) > 1: masks['one core, two threads'] = topology[0][:2]
    for n in (2, 4, 8):
        if len(topology) >= n: masks[f'{n} cores'] = [c[0] for c in topology[:n]]
    masks['all'] = [c for core in topology for c in core]
    if len(topology) < 4: print('UNRUN: masks of 4 and 8 cores (too few cores)')
    bad = 0
    with tempfile.TemporaryDirectory() as td:
        t = pathlib.Path(td)
        env0 = {k: v for k, v in os.environ.items() if not k.startswith(('OMP_', 'SOX_', 'GOMP_'))}
        sox = str(a.sox.resolve())
        subprocess.run([sox, '-R', '-n', '-r', '44100', '-c', '2', '-b', '24', str(t / 'in.wav'),
                        'synth', str(a.seconds), 'pinknoise', 'vol', '.4'], check=True, env=env0)

        def run(args, out, mask=None, threads=None):
            env = dict(env0)
            cmd = [sox, '-V3', '-R']
            if threads: env['OMP_NUM_THREADS'] = str(threads); cmd.append('--multi-threaded')
            q = subprocess.run(cmd + [str(x) for x in args] + [str(out)], env=env, capture_output=True, text=True,
                               preexec_fn=(lambda: os.sched_setaffinity(0, mask)) if mask else None)
            if q.returncode: return None, None, q.stderr[-300:]
            team = re.search(r'native DSD \w+: (\d+) thread', q.stderr)
            eff = sorted(set(re.findall(r'channel (\d+): workers requested \d+, effective (\d+)', q.stderr)))
            return hashlib.sha256(out.read_bytes()).hexdigest(), int(team[1]) if team else None, eff
        jobs = [(f'{e} workers={w} {" ".join(pre) or "standard"}',
                 [*pre, f'--{e}-workers', w, '--encode', e, t / 'in.wav', '-r', 2822400], False)
                for e in ('sdm7', 'sdm12') for w in (1, 2, 3) for pre in ([], ['--precision', '64'])]
        jobs += [(f'binary64 dsd{64 * r}', ['--precision', '64', t / 'in.wav', '-r', 2822400 * r], True)
                 for r in (1, 4, 8, 16)]
        for name, args, team_job in jobs:
            want, _, err = run(args, t / 'o.dsf')
            if not want: print(f'FAIL {name} serial: {err}'); bad += 1; continue
            for label, mask in masks.items():
                for threads in (None, 16):
                    if team_job and not threads: continue
                    got, team, eff = run(args, t / 'o.dsf', set(mask), threads)
                    ok = got == want and (not team_job or team == min(5, len(mask)))
                    bad += not ok
                    print(f'{"PASS" if ok else "FAIL"} {name}; {label}; '
                          f'{"--multi-threaded" if threads else "serial"}: team {team}, '
                          f'reduced workers {eff or "none"}', flush=True)
    print(f'{"FAIL" if bad else "PASS"} worker topology check, {bad} failed')
    return bool(bad)


if __name__ == '__main__':
    sys.exit(main())
