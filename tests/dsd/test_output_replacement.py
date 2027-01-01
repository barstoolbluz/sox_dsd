#!/usr/bin/env python3
"""OI-W10-17: a job that fails or is stopped keeps the file it would replace.

Signals, write errors, a bad input, a failed flush and a target that another
program replaced must all leave the existing file with its bytes, mode and
inode, leave no other file, and give a nonzero exit status. Links stay links.
An interposer (built here) makes the filesystem calls fail or records them.
Linux only.
"""
from __future__ import annotations

import argparse
import os
from pathlib import Path
import resource
import signal
import stat
import struct
import subprocess
import sys
import tempfile
import time

OLD = b'previous destination\x00\xff\n' * 50

SHIM = r'''
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
static void note(const char *what)
{
  const char *log=getenv("SHIM_LOG");
  int fd;
  if (!log) return;
  fd=((int (*)(const char *,int,...))dlsym(RTLD_NEXT,"open"))(log,O_WRONLY|O_CREAT|O_APPEND,0600);
  if (fd<0) return;
  if (write(fd,what,strlen(what))<0) {}
  close(fd);
}
static int on(const char *name) {const char *v=getenv("SHIM_FAIL");return v && strstr(v,name);}
#define OPEN(name) int name(const char *path,int flags,...) { \
  mode_t mode=0; va_list a; va_start(a,flags); \
  if (flags&(O_CREAT|__O_TMPFILE)) mode=va_arg(a,mode_t); va_end(a); \
  if ((flags&__O_TMPFILE) && on("tmpfile")) {errno=EOPNOTSUPP;return -1;} \
  return ((int (*)(const char *,int,...))dlsym(RTLD_NEXT,#name))(path,flags,mode);}
OPEN(open)
OPEN(open64)
int fsync(int fd)
{
  note("fsync\n");
  if (on("fsync")) {errno=EIO;return -1;}
  return ((int (*)(int))dlsym(RTLD_NEXT,"fsync"))(fd);
}
int rename(const char *from,const char *to)
{
  note("rename\n");
  if (on("rename")) {errno=EACCES;return -1;}
  return ((int (*)(const char *,const char *))dlsym(RTLD_NEXT,"rename"))(from,to);
}
'''


def check(ok, why):
    if not ok:
        raise AssertionError(why)


def short_disk(limit):
    signal.signal(signal.SIGXFSZ, signal.SIG_IGN)  # a write error instead
    resource.setrlimit(resource.RLIMIT_FSIZE, (limit, limit))


class Place:
    """One output directory with an existing file, perhaps behind a link."""

    def __init__(self, root, ext, link=False):
        self.dir = Path(tempfile.mkdtemp(dir=root))
        self.out = self.dir / f'out.{ext}'
        self.file = self.dir / f'real.{ext}' if link else self.out
        self.file.write_bytes(OLD)
        self.file.chmod(0o640)
        self.inode = self.file.stat().st_ino
        if link:
            self.out.symlink_to(self.file)
        self.names = sorted(os.listdir(self.dir))

    def untouched(self, what):
        now = sorted(os.listdir(self.dir))
        check(now == self.names, f'{what}: files {now}, before {self.names}')
        check(self.file.read_bytes() == OLD, f'{what}: the existing file changed')
        st = self.file.stat()
        check(st.st_ino == self.inode and stat.S_IMODE(st.st_mode) == 0o640, f'{what}: inode or mode')
        if self.out != self.file:
            check(self.out.is_symlink(), f'{what}: the link is gone')


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--sox', type=Path, required=True)
    ap.add_argument('--cc', default=os.environ.get('CC', 'cc'))
    a = ap.parse_args()
    if not sys.platform.startswith('linux'):
        print('NOT RUN: Linux only')
        return 0
    sox = a.sox.resolve()
    env0 = {k: v for k, v in os.environ.items() if not k.startswith(('SOX_', 'SHIM_'))}
    env0.update(LC_ALL='C', OMP_NUM_THREADS='2')
    done = []
    with tempfile.TemporaryDirectory(prefix='sox-keep-') as td:
        d = Path(td)
        (d / 'shim.c').write_text(SHIM)
        subprocess.run([*a.cc.split(), '-shared', '-fPIC', '-O1', '-w', '-o', d / 'shim.so', d / 'shim.c', '-ldl'],
                       check=True)

        def make(*args):
            subprocess.run([sox, '-R', *map(str, args)], check=True, env=env0, capture_output=True)

        make('-n', '-r', '44100', '-c', '2', '-b', '24', d / 'long.wav', 'synth', '40', 'sine', '997', 'vol', '.25')
        make(d / 'long.wav', '-r', '2822400', d / 'long.dsf')
        make(d / 'long.wav', d / 'short.wav', 'trim', '0', '3')
        make(d / 'short.wav', '-r', '2822400', d / 'short.dsf')
        # A finite start and one NaN near the end: an error in mid-job.
        frames = 30000
        body = b''.join(struct.pack('<2f', .1, float('nan') if i == frames - 100 else .1) for i in range(frames))
        (d / 'nan.wav').write_bytes(b'RIFF' + struct.pack('<I', 36 + len(body)) + b'WAVEfmt ' +
                                    struct.pack('<IHHIIHH', 16, 3, 2, 44100, 352800, 8, 32) + b'data' +
                                    struct.pack('<I', len(body)) + body)
        raw = (d / 'short.dsf').read_bytes()
        (d / 'cut.dsf').write_bytes(raw[:len(raw) // 2])

        P64 = ('--precision', '64')
        # name, leading options, input, output options, extension, effects
        routes = [
            ('decode wav', (), 'dsf', ('-r', '192000', '-b', '24'), 'wav', ('rate', '-u', '192000')),
            ('decode flac', (), 'dsf', ('-r', '192000', '-b', '24'), 'flac', ()),
            ('decode aiff', (), 'dsf', ('-r', '192000', '-b', '24'), 'aiff', ('rate', '-u', '192000')),
            ('encode dsf', (), 'wav', ('-r', '11289600'), 'dsf', ()),
            ('transcode dff', (), 'dsf', ('-r', '11289600'), 'dff', ()),
            ('binary64 decode', P64, 'dsf', ('-r', '192000', '-e', 'float', '-b', '64'), 'wav', ()),
            ('binary64 encode', P64, 'wav', ('-r', '11289600'), 'dsf', ()),
            ('binary64 transcode', P64, 'dsf', ('-r', '11289600'), 'dsf', ()),
            ('binary64 pcm', P64, 'wav', ('-e', 'float', '-b', '64'), 'wav', ()),
            ('binary64 pcm effects', P64, 'wav', ('-b', '24'), 'w64', ('bass', '3', 'rate', '-v', '192000')),
            ('binary64 effects', P64, 'dsf', ('-r', '192000', '-b', '24'), 'flac', ('highpass', '20')),
        ]

        def command(route, source, out):
            _, lead, kind, options, _, effects = route
            return [str(sox), '-R', *lead, str(d / f'{source}.{kind}'), *options, str(out), *effects]

        def case(name, fn):
            fn()
            done.append(name)
            print('PASS', name, flush=True)

        def interrupted(route, sig, link=False, named=False, nohup=False):
            place = Place(d, route[4], link)
            env = dict(env0)
            if named:
                env.update(LD_PRELOAD=str(d / 'shim.so'), SHIM_FAIL='tmpfile')
            p = subprocess.Popen(command(route, 'long', place.out), env=env, stdout=subprocess.DEVNULL,
                                 stderr=subprocess.PIPE,
                                 preexec_fn=lambda: [signal.signal(x, signal.SIG_IGN if nohup else signal.SIG_DFL)
                                                     for x in (signal.SIGHUP, signal.SIGINT, signal.SIGQUIT)])
            staged = False
            while p.poll() is None and not staged:
                try:
                    for fd in Path(f'/proc/{p.pid}/fd').iterdir():
                        to = os.readlink(fd)
                        staged |= to.endswith('(deleted)') and str(place.dir) in to or '/.sox-' in to
                except OSError:
                    pass
            time.sleep(.05)
            check(p.poll() is None, f'{route[0]}: finished before the signal')
            p.send_signal(sig)
            err = p.communicate(timeout=300)[1]
            if nohup:
                check(p.returncode == 0, f'ignored SIGHUP ended the job: {p.returncode}')
                return
            check(p.returncode != 0, f'{route[0]}: {sig.name} gave success: {err[-400:]!r}')
            if sig in (signal.SIGHUP, signal.SIGQUIT, signal.SIGKILL):
                check(p.returncode == -sig, f'{route[0]}: {sig.name} gave {p.returncode}')
            if sig == signal.SIGKILL and named:
                left = [x for x in os.listdir(place.dir) if x.startswith('.sox-')]
                check(len(left) == 1, left)  # nothing can remove it: recorded limit
                os.unlink(place.dir / left[0])
            place.untouched(f'{route[0]} {sig.name}: {err[-200:]!r}')

        def failed(route, source='short', shim=None, limit=None, link=False, also=None, why=None):
            place = Place(d, route[4], link)
            env = dict(env0)
            if shim:
                env.update(LD_PRELOAD=str(d / 'shim.so'), SHIM_FAIL=shim)
            r = subprocess.run(command(route, source, place.out), env=env, capture_output=True,
                               preexec_fn=(lambda: short_disk(limit)) if limit else None)
            check(r.returncode > 0, f'{route[0]} {source}: rc {r.returncode}: {r.stderr[-300:]!r}')
            check(not why or why in r.stderr, r.stderr)
            place.untouched(f'{route[0]} {source} {shim}: {r.stderr[-300:]!r}')

        for route in routes:
            # The plain copy is over before a signal can arrive.
            for sig in (signal.SIGINT, signal.SIGTERM) if route[0] != 'binary64 pcm' else ():
                case(f'{route[0]}: {sig.name}', lambda: interrupted(route, sig))
            case(f'{route[0]}: write error', lambda: failed(route, limit=40000))
            case(f'{route[0]}: write error behind a link', lambda: failed(route, limit=40000, link=True))
        decode = routes[0]
        for sig in (signal.SIGHUP, signal.SIGINT, signal.SIGQUIT, signal.SIGTERM, signal.SIGKILL):
            case(f'{sig.name}, no O_TMPFILE', lambda: interrupted(decode, sig, named=True))
            case(f'{sig.name}, link', lambda: interrupted(decode, sig, link=True))
        case('ignored SIGHUP', lambda: interrupted(decode, signal.SIGHUP, named=True, nohup=True))
        case('binary64 encode: NaN near the end', lambda: failed(routes[6], source='nan'))
        for route in routes:
            if route[2] == 'dsf':
                case(f'{route[0]}: truncated input', lambda: failed(route, source='cut'))
        for route in routes:
            for shim in ('fsync', 'rename', 'tmpfile fsync'):
                case(f'{route[0]}: failed {shim}',
                     lambda: failed(route, shim=shim, why=b'the existing file is unchanged'))

        def order():
            place = Place(d, 'wav')
            log = d / 'log'
            subprocess.run(command(decode, 'short', place.out), check=True, capture_output=True,
                           env=dict(env0, LD_PRELOAD=str(d / 'shim.so'), SHIM_LOG=str(log)))
            check(log.read_text().split() == ['fsync', 'rename'], log.read_text())
            check(place.out.read_bytes()[:4] == b'RIFF' and sorted(os.listdir(place.dir)) == place.names, 'result')
        case('the data is flushed before the rename', order)

        def replaced(remove):
            place = Place(d, 'dsf')
            p = subprocess.Popen(command(routes[3], 'long', place.out), env=env0, stderr=subprocess.PIPE)
            time.sleep(.5)
            check(p.poll() is None, 'finished too early')
            if remove:
                place.out.unlink()
            else:
                (place.dir / 'new').write_bytes(b'theirs')
                (place.dir / 'new').rename(place.out)
            err = p.communicate(timeout=300)[1]
            if remove:
                check(p.returncode == 0 and place.out.read_bytes()[:4] == b'DSD ', err[-300:])
            else:
                check(p.returncode > 0 and place.out.read_bytes() == b'theirs', err[-300:])
                check(b'another program replaced it' in err, err[-300:])
            check(sorted(os.listdir(place.dir)) == place.names, os.listdir(place.dir))
        case('the target was replaced during the job', lambda: replaced(False))
        case('the target was removed during the job', lambda: replaced(True))

        def absent_target(ext):
            place = Path(tempfile.mkdtemp(dir=d))
            link = place / f'out.{ext}'
            link.symlink_to(place / 'real')
            route = next(r for r in routes if r[4] == ext)
            r = subprocess.run(command(route, 'short', link), env=env0, capture_output=True,
                               preexec_fn=lambda: short_disk(40000))
            check(r.returncode > 0 and link.is_symlink() and os.listdir(place) == [link.name],
                  f'{ext}: {os.listdir(place)}')
        for ext in ('wav', 'flac', 'aiff', 'dsf'):
            case(f'failed {ext} output through a link to no file: the link stays', lambda: absent_target(ext))
    print(f'PASS output replacement: {len(done)} cases')
    return 0


if __name__ == '__main__':
    sys.exit(main())
