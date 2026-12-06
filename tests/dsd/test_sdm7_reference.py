#!/usr/bin/env python3
"""Frozen R6 differential qualification with versioned, per-attempt receipts.
A numerical match and effective worker coverage are distinct. The receipt
history is append/deduplicate only: completed failures cannot be filtered out.
"""
import argparse
import hashlib
import json
import os
import re
import signal
import subprocess
import sys
import tempfile
from pathlib import Path

SCHEMA_VERSION = 2
TIERS = ('portable', 'avx', 'avx2', 'avx512')
FREQUENCIES = (0, 1000, 10000, 21997)
HEX = re.compile(r'[0-9a-f]{64}')
EXECUTION = re.compile(r'sdm7-(portable|avx|avx2|avx512) workers=(\d+) '
                       r'actual=(\d+)\.\.(\d+) calls=(\d+) samples=(\d+)')
FIELDS = {'case', 'tier', 'workers', 'irregular', 'samples', 'input_sha256',
          'expected_sha256', 'expected_bytes', 'returncode', 'stderr',
          'sha256', 'actual_bytes', 'match', 'status'}


def require(condition, message):
    if not condition:
        raise ValueError(message)


def digest(data):
    return hashlib.sha256(data).hexdigest()


def integer(value):
    return type(value) is int


def hash_value(value):
    return isinstance(value, str) and HEX.fullmatch(value) is not None


def key(rec):
    return rec['case'], rec['tier'], rec['workers'], rec['irregular']


def numerical_match(rec):
    return (rec['returncode'] == 0 and rec['sha256'] == rec['expected_sha256']
            and rec['actual_bytes'] == rec['expected_bytes'])


def classify(rec):
    if rec['returncode'] is None or rec['returncode'] in (
            -signal.SIGHUP, -signal.SIGINT, -signal.SIGTERM, -signal.SIGKILL):
        return 'interrupted'
    if not numerical_match(rec):
        return 'failed'
    m = EXECUTION.fullmatch(rec['stderr'])
    if not m:
        return 'failed'
    tier, request, lo, hi, calls, samples = m.groups()
    request, lo, hi, calls, samples = map(int, (request, lo, hi, calls, samples))
    expected = rec['workers'] if rec['tier'] == 'avx512' else 0
    expected_calls = samples // 32768 + int(samples % 32768 >= 128)
    if (tier != rec['tier'] or request != rec['workers'] or samples != rec['samples']
            or calls != expected_calls or calls <= 0 or not 0 <= lo <= hi <= expected):
        return 'failed'
    return 'passed' if lo == hi == expected else 'shortfall'


def validate_receipt(rec):
    require(isinstance(rec, dict) and set(rec) == FIELDS, 'invalid receipt fields')
    require(isinstance(rec['case'], str) and rec['case'] and rec['tier'] in TIERS
            and integer(rec['workers']) and 0 <= rec['workers'] <= 3
            and type(rec['irregular']) is bool, 'invalid case key')
    require(integer(rec['samples']) and rec['samples'] > 0
            and integer(rec['expected_bytes']) and rec['expected_bytes'] > rec['samples']
            and hash_value(rec['input_sha256']) and hash_value(rec['expected_sha256']),
            'invalid stimulus or expected output identity')
    rc = rec['returncode']
    require(rc is None or integer(rc), 'invalid exit status')
    require(isinstance(rec['stderr'], str) and type(rec['match']) is bool,
            'invalid result fields')
    sha, size = rec['sha256'], rec['actual_bytes']
    require((sha is None and size is None) or
            (rc == 0 and hash_value(sha) and integer(size) and size >= 0),
            'invalid actual output identity')
    require(rec['match'] == numerical_match(rec) and rec['status'] == classify(rec),
            'contradictory result or execution metadata')


def add_attempt(history, rec):
    attempts = history.setdefault(key(rec), [])
    if rec not in attempts:
        attempts.append(rec)


def load_prior(paths, identity, selected, history):
    for path in paths:
        try:
            old = json.loads(path.read_text())
            require(isinstance(old, dict) and all(old.get(k) == v for k, v in identity.items()),
                    'incompatible receipt schema/checker/oracle/controller/unit; rerun legacy receipts')
            require(old.get('status') in ('running', 'passed', 'scoped', 'failed', 'interrupted')
                    and isinstance(old.get('rows'), list), 'invalid or rejected receipt campaign')
            for rec in old['rows']:
                validate_receipt(rec)
                if key(rec) in selected:
                    add_attempt(history, rec)
        except (OSError, ValueError, TypeError) as exc:
            raise ValueError(f'{path}: {exc}') from exc


def eligible(attempts, stimulus):
    """Reconcile *all* attempts before choosing a reusable full-coverage match."""
    for rec in attempts:
        require(all(rec[k] == v for k, v in stimulus.items()),
                f'incompatible stimulus or expected output for {key(rec)}')
    if any(rec['status'] == 'failed' for rec in attempts):
        return 'failed', None
    # Identical successes can be deduplicated. Shortfalls/interruption never
    # substitute for execution of a different effective worker configuration.
    for rec in attempts:
        if rec['status'] == 'passed':
            return 'passed', rec
    return 'unexecuted', None


def atomic_json(out, data):
    out.parent.mkdir(parents=True, exist_ok=True)
    # Unique sibling, same filesystem; a crash cannot expose a partial JSON.
    with tempfile.NamedTemporaryFile(mode='w', dir=out.parent, prefix=out.name + '.',
                                     suffix='.tmp', delete=False) as f:
        tmp = Path(f.name)
        try:
            json.dump(data, f, indent=2)
            f.write('\n')
            f.close()
            tmp.replace(out)
        finally:
            tmp.unlink(missing_ok=True)


def run_case(unit, inp, output, case, stimulus, expected):
    name, tier, w, irregular = case
    rec = dict(case=name, tier=tier, workers=w, irregular=irregular, **stimulus,
               returncode=None, stderr='', sha256=None, actual_bytes=None, match=False)
    output.unlink(missing_ok=True)
    actual = None
    try:
        run = subprocess.run([str(unit), str(inp), str(output), str(w), str(int(irregular))],
                             env={**os.environ, 'SOX_DSD_SDM7_BACKEND': tier},
                             capture_output=True, text=True, timeout=1800)
        rec.update(returncode=run.returncode, stderr=run.stderr.strip())
        if run.returncode == 0 and output.is_file():
            actual = output.read_bytes()
            rec.update(sha256=digest(actual), actual_bytes=len(actual))
    except (subprocess.TimeoutExpired, KeyboardInterrupt) as exc:
        # A comparison interrupted even after a zero child exit is unfinished.
        # Do not turn a partially read output into a completed mismatch.
        actual = None
        rec.update(returncode=None, stderr=type(exc).__name__, sha256=None, actual_bytes=None)
    rec.update(match=rec['returncode'] == 0 and actual == expected, status=classify(rec))
    validate_receipt(rec)
    return rec


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--r13', type=Path, required=True)
    p.add_argument('--unit', type=Path, required=True)
    p.add_argument('--out', type=Path, required=True)
    mode = p.add_mutually_exclusive_group()
    mode.add_argument('--recovery-only', action='store_true')
    mode.add_argument('--witness-only', action='store_true')
    p.add_argument('--frequency', type=int, choices=FREQUENCIES, action='append')
    p.add_argument('--resume-from', type=Path, action='append', default=[])
    p.add_argument('--tier', choices=TIERS, action='append')
    p.add_argument('--workers', type=int, choices=range(4), action='append')
    a = p.parse_args()
    root, unit, out = a.r13.resolve(), a.unit.resolve(), a.out.resolve()
    resume = [q.resolve() for q in a.resume_from]
    require(out not in resume, 'use a distinct --out to preserve resume inputs')
    checker_hash = digest(Path(__file__).resolve().read_bytes())
    sys.path.insert(0, str(root / 'tools'))
    os.chdir(root)
    import numpy as np
    from qualify_r4 import State, Stats, backend, call, coeff, controller, load_candidate, CID, signals, fixture, FS, stats
    from bench_r9_adaptive import heldout

    oracle = root / 'build/libsdm7-r6-portable.so'
    identity = dict(schema_version=SCHEMA_VERSION, checker_sha256=checker_hash,
                    oracle_sha256=digest(oracle.read_bytes()), controller=CID,
                    unit_sha256=digest(unit.read_bytes()))
    lib, fn = backend(oracle)
    row = load_candidate(CID)
    c, v = coeff(row), controller(row)
    tiers = list(dict.fromkeys(a.tier or TIERS))
    workers = list(dict.fromkeys(a.workers if a.workers is not None else range(4)))
    cases = [] if a.witness_only else list(signals(8192)) + list(heldout(8192))
    if not a.recovery_only:
        cases.extend((f'witness-{f}', np.tile(fixture(f), 2)[:FS*5//4], 0.)
                     for f in dict.fromkeys(a.frequency or FREQUENCIES))
    keys = [(name, tier, w, chunk) for name, _, _ in cases for tier in tiers
            for w in workers for chunk in (False, True)]
    selected = set(keys)
    require(len(keys) == len(selected) and keys, 'invalid campaign scope')
    history, verified = {}, {}
    manifest = dict(identity, scope=dict(cases=[name for name, _, _ in cases],
                                         tiers=tiers, workers=workers), status='running')

    def save(status='running', error=None):
        manifest['status'] = status
        manifest['rows'] = [rec for k in keys for rec in history.get(k, [])]
        manifest['coverage'] = dict(selected=len(keys),
            passed=sum(s == 'passed' for s in verified.values()),
            shortfall=sum(s == 'shortfall' for s in verified.values()),
            failed=sum(s == 'failed' for s in verified.values()),
            unexecuted=len(keys)-sum(s != 'interrupted' for s in verified.values()))
        if error is not None:
            manifest['error'] = error
        atomic_json(out, manifest)

    loaded = False
    try:
        load_prior(resume, identity, selected, history)
        loaded = True
        # Retain *all* selected prior attempts, even those not yet revalidated,
        # so another interruption cannot erase a completed failure later in scope.
        save()
        with tempfile.TemporaryDirectory(prefix='sdm7-parity-') as tmp:
            inp, output = Path(tmp) / 'input.bin', Path(tmp) / 'out.bin'
            for name, x, dc in cases:
                x = (np.full(8192, dc, dtype=np.float64) if x is None else
                     np.ascontiguousarray(x, dtype=np.float64))
                n = len(x)
                data = x.tobytes()
                inp.write_bytes(data)
                s, r = State(), Stats()
                rc, y = call(fn, c, v, s, r, n, x, 0., True)
                require(rc == 0 and r.samples == n, f'oracle failure: {name}, {rc}, {r.samples}')
                expected = y.tobytes() + bytes(s) + bytes(r)
                stimulus = dict(samples=n, input_sha256=digest(data),
                                expected_sha256=digest(expected), expected_bytes=len(expected))
                if name.startswith('witness-'):
                    f = name.split('-')[1]
                    ref = json.loads((root / 'evidence/measurement' / CID / (f + '.json')).read_text())
                    require(ref['bits_sha256'] == digest(np.packbits(y > 0, bitorder='big').tobytes())
                            and ref['state_hex'] == [z.hex() for z in s.s]
                            and ref['stats'] == stats(r), f'frozen witness mismatch: {name}')
                for tier in tiers:
                    for w in workers:
                        for chunk in (False, True):
                            k = (name, tier, w, chunk)
                            status, cached = eligible(history.get(k, []), stimulus)
                            if status == 'failed':
                                verified[k] = status
                                raise ValueError(f'completed failure retained for {k}; investigate and start a separate campaign')
                            if cached is not None:
                                verified[k] = 'passed'
                                save()
                                print(*k, 'REUSED verified receipt', flush=True)
                                continue
                            rec = run_case(unit, inp, output, k, stimulus, expected)
                            add_attempt(history, rec)
                            verified[k] = rec['status']
                            save()
                            print(*k, rec['status'].upper(), rec['stderr'], flush=True)
                            if rec['status'] == 'failed':
                                raise ValueError(f'completed comparison failed for {k}')
                            if rec['status'] == 'interrupted':
                                save('interrupted')
                                return 130
        if all(verified.get(k) == 'passed' for k in keys):
            save('passed')
            print('PASS selected scope:', len(keys), 'complete comparisons with effective worker coverage', flush=True)
            return 0
        save('scoped')
        print('SCOPED worker shortfall; not full qualification:', manifest['coverage'], flush=True)
        return 2
    except KeyboardInterrupt:
        save('interrupted' if loaded else 'rejected')
        return 130
    except (OSError, ValueError, TypeError, KeyError) as exc:
        save('failed' if 'failed' in verified.values() else 'rejected', str(exc))
        print(f'FAIL: {exc}', file=sys.stderr, flush=True)
        return 1


if __name__ == '__main__':
    sys.exit(main())
