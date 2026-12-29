#!/usr/bin/env python3
"""Linux native binary64 DSD stdout device admission and failure controls."""
import argparse
import hashlib
import os
import pathlib
import pty
import select
import subprocess
import tempfile

p = argparse.ArgumentParser()
p.add_argument('--sox', type=pathlib.Path, required=True)
p.add_argument('--pcm', type=pathlib.Path, required=True)
p.add_argument('--dsd', type=pathlib.Path, required=True)
a = p.parse_args()
env = {k: v for k, v in os.environ.items()
       if not k.startswith(('SOX_', 'LSX_', 'OMP_', 'GOMP_', 'KMP_', 'LD_', 'GLIBC_TUNABLES'))}
env.update(LC_ALL='C', OMP_NUM_THREADS='1')
sox = str(a.sox.resolve())
failures = count = 0

def run(cmd, stdout):
    return subprocess.run(cmd, stdout=stdout, stderr=subprocess.PIPE,
                          env=env, timeout=120)

def record(name, q, ok, payload=b''):
    global failures, count
    count += 1
    failures += not ok
    print(name, 'PASS' if ok else 'FAIL', q.returncode,
          hashlib.sha256(payload).hexdigest() if payload else '-',
          q.stderr.decode(errors='replace').strip().replace(str(td) + '/', ''))

def refused(q):
    return q.returncode != 0

with tempfile.TemporaryDirectory() as tmp:
    td = pathlib.Path(tmp)
    for kind, source, rate in (('pcm', a.pcm, 'dsd64'),
                               ('transcode', a.dsd, 'dsd128')):
        for fmt in ('dsf', 'dff'):
            for mode, opts in (('direct', []), ('auto', ['--auto-headroom'])):
                label = f'{kind}.{fmt}.{mode}'
                base = [sox, '--precision', '64', *opts, str(source.resolve()),
                        '-r', rate, '-t', fmt]
                cmd = [*base, '-']
                named = td / f'{label}.named.{fmt}'
                q = run([*base, str(named)], subprocess.DEVNULL)
                payload = named.read_bytes() if named.is_file() else b''
                record(label + '.named', q, q.returncode == 0 and bool(payload), payload)
                regular = td / f'{label}.stdout.{fmt}'
                with regular.open('wb') as f:
                    q = run(cmd, f)
                data = regular.read_bytes()
                record(label + '.regular', q, q.returncode == 0 and bool(payload)
                       and data == payload, data)
                with open(os.devnull, 'wb') as f:
                    q = run(cmd, f)
                record(label + '.null', q, q.returncode == 0 and not q.stderr)
                q = run(cmd, subprocess.PIPE)
                record(label + '.pipe', q, refused(q) and not q.stdout)
                # A seekable device with a failing write must not report success.
                with open('/dev/full', 'wb') as f:
                    q = run(cmd, f)
                record(label + '.full', q, refused(q))
                # Keep the remaining controls on the direct route: descriptor
                # admission is shared by direct and AUTO at the writer.
                if mode != 'direct':
                    continue
                with open(os.devnull, 'ab') as f:
                    q = run(cmd, f)
                record(label + '.null-append', q, refused(q))
                with open(os.devnull, 'rb') as f:
                    q = run(cmd, f)
                record(label + '.null-readonly', q, refused(q))
                # A terminal is a character device, but not seekable.
                master, slave = pty.openpty()
                try:
                    q = run(cmd, slave)
                    readable, _, _ = select.select([master], [], [], 0)
                    data = os.read(master, 4096) if readable else b''
                    record(label + '.pty', q, refused(q) and not data)
                finally:
                    os.close(slave)
                    os.close(master)
                # Existing caller-owned regular descriptors must remain intact.
                sentinel = td / 'protected'
                for access in ('r+b', 'ab', 'rb'):
                    sentinel.write_bytes(b'preserve this file')
                    with sentinel.open(access) as f:
                        q = run(cmd, f)
                    record(label + '.protected-' + access, q, refused(q)
                           and sentinel.read_bytes() == b'preserve this file')
                # Named special destinations are intentionally not enabled.
                q = run([*base, os.devnull], subprocess.DEVNULL)
                record(label + '.named-device', q, refused(q))
print(f'{count-failures}/{count} passed; {failures} failed')
raise SystemExit(bool(failures))
