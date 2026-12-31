#!/usr/bin/env python3
"""Native binary64 worker team: output identity and actual thread use.

Every encode, decode and transcode must give the bytes of the one-thread run
for every thread count and CPU mask, and with --reference also the bytes of
that SoX binary (for example the 2.0.2 release). -V3 states the team size.

The tier cases repeat encodes and decodes with the fast paths limited by
SOX_DSD_SDM_LANES (modulators) and SOX_DSD_CASCADE (decoder filters), and for
every SOX_DSD_KERNEL_FIR tier: 0 selects the one-sample reference kernels, so
these cases compare the fast kernels with them on any host.

A small library replaces omp_get_num_procs() (needs a dynamic OpenMP
runtime), so that all thread counts really start on any host; the CPU mask
cases run without it. For the SDM-7 and SDM-12 speculative workers it also
presents 16 single-thread cores and accepts every affinity request.

--tsan is for a ThreadSanitizer build: Clang with libomp, and Archer as the
OpenMP tool, which gives the sanitizer the synchronization of the OpenMP
locks around the shared FFT tables and of the effects-chain workers. Any
report fails the case. The full matrix is DSD64..DSD1024 x 1, 2, 6 channels
x 1, 2, 3, 4, 8, 16 threads, encode and decode (both profiles)."""
import argparse, hashlib, itertools, os, pathlib, random, re, struct, subprocess, sys, tempfile

RATES = (1, 2, 4, 8, 16)
THREADS = (1, 2, 3, 4, 8, 16)
F64 = ['-t', 'wav', '-e', 'floating-point', '-b', '64']


SHIM = r'''
#define _GNU_SOURCE
#include <dlfcn.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
int omp_get_num_procs(void) {const char *e=getenv("TEST_PROCS");return e?atoi(e):1;}
static __thread int own,next_own;
static __thread cpu_set_t mask,next_mask;
int sched_getaffinity(pid_t p,size_t n,cpu_set_t *m) {
  int (*real)(pid_t,size_t,cpu_set_t *)=dlsym(RTLD_NEXT,"sched_getaffinity");
  if (!getenv("TEST_CORES")) return real(p,n,m);
  memset(m,0,n);
  if (own) memcpy(m,&mask,n<sizeof(mask)?n:sizeof(mask));
  else for (int i=0;i<16;++i) CPU_SET(i,m);
  return 0;
}
int sched_setaffinity(pid_t p,size_t n,const cpu_set_t *m) {
  int (*real)(pid_t,size_t,const cpu_set_t *)=dlsym(RTLD_NEXT,"sched_setaffinity");
  if (!getenv("TEST_CORES")) return real(p,n,m);
  memset(&mask,0,sizeof(mask));memcpy(&mask,m,n<sizeof(mask)?n:sizeof(mask));own=1;
  return 0;
}
int pthread_attr_setaffinity_np(pthread_attr_t *a,size_t n,const cpu_set_t *m) {
  int (*real)(pthread_attr_t *,size_t,const cpu_set_t *)=dlsym(RTLD_NEXT,"pthread_attr_setaffinity_np");
  if (!getenv("TEST_CORES")) return real(a,n,m);
  memset(&next_mask,0,sizeof(next_mask));memcpy(&next_mask,m,n<sizeof(next_mask)?n:sizeof(next_mask));
  next_own=1;
  return 0;
}
/* A new thread has the mask of its attributes, or else its creator's. */
struct start {void *(*f)(void *);void *arg;int own;cpu_set_t mask;};
static void *started(void *opaque) {
  struct start s=*(struct start *)opaque;
  free(opaque);own=s.own;mask=s.mask;
  return s.f(s.arg);
}
int pthread_create(pthread_t *t,const pthread_attr_t *a,void *(*f)(void *),void *arg) {
  int (*real)(pthread_t *,const pthread_attr_t *,void *(*)(void *),void *)=dlsym(RTLD_NEXT,"pthread_create");
  struct start *s;
  int rc;
  if (!getenv("TEST_CORES") || !(s=malloc(sizeof(*s)))) return real(t,a,f,arg);
  s->f=f;s->arg=arg;s->own=next_own?1:own;s->mask=next_own?next_mask:mask;
  next_own=0;
  rc=real(t,a,started,s);
  if (rc) free(s);
  return rc;
}
int pthread_setaffinity_np(pthread_t t,size_t n,const cpu_set_t *m) {
  int (*real)(pthread_t,size_t,const cpu_set_t *)=dlsym(RTLD_NEXT,"pthread_setaffinity_np");
  /* The controller pools only ever set and read the calling thread. */
  return getenv("TEST_CORES")?sched_setaffinity(0,n,m):real(t,n,m);
}
int pthread_getaffinity_np(pthread_t t,size_t n,cpu_set_t *m) {
  int (*real)(pthread_t,size_t,cpu_set_t *)=dlsym(RTLD_NEXT,"pthread_getaffinity_np");
  return getenv("TEST_CORES")?sched_getaffinity(0,n,m):real(t,n,m);
}
static FILE *core(const char *p,const char *m,const char *name) {
  FILE *(*real)(const char *,const char *)=dlsym(RTLD_NEXT,name);
  int cpu;
  if (getenv("TEST_CORES") && sscanf(p,"/sys/devices/system/cpu/cpu%d/topology/thread_siblings_list",&cpu)==1) {
    FILE *f=tmpfile();
    if (f) {fprintf(f,"%d\n",cpu);rewind(f);}
    return f;
  }
  return real(p,m);
}
FILE *fopen(const char *p,const char *m) {return core(p,m,"fopen");}
FILE *fopen64(const char *p,const char *m) {return core(p,m,"fopen64");}
'''


def wav24(path, channels, frames, rate, seed):
    rng = random.Random(seed)
    raw = bytearray()
    phase = [0.0] * channels
    for n in range(frames):
        for c in range(channels):
            # A bounded walk plus noise: broadband, finite, below full scale.
            phase[c] = max(-1.0, min(1.0, phase[c] + rng.uniform(-.2, .2)))
            v = int((phase[c] * .25 + rng.uniform(-.05, .05)) * 8388607)
            raw += struct.pack('<i', v)[:3]
    fmt = struct.pack('<HHIIHHHHI', 0xfffe, channels, rate, rate * channels * 3,
                      channels * 3, 24, 22, 24, {1: 4, 2: 3, 6: 0x3f}[channels])
    fmt += bytes.fromhex('0100000000001000800000aa00389b71')
    path.write_bytes(b'RIFF' + struct.pack('<I', 4 + 8 + len(fmt) + 8 + len(raw)) + b'WAVE' +
                     b'fmt ' + struct.pack('<I', len(fmt)) + fmt +
                     b'data' + struct.pack('<I', len(raw)) + raw)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--sox', type=pathlib.Path, required=True)
    p.add_argument('--reference', type=pathlib.Path)
    p.add_argument('--full', action='store_true', help='complete matrix (default: a sample of it)')
    p.add_argument('--seconds', type=float, default=.25)
    p.add_argument('--only', default='', help='run the cases whose name contains this')
    p.add_argument('--tsan', metavar='ARCHER_LIBRARY', help='run a ThreadSanitizer build')
    a = p.parse_args()
    bad = cases = 0
    with tempfile.TemporaryDirectory() as tmp:
        t = pathlib.Path(tmp)
        (t / 'procs.c').write_text(SHIM)
        subprocess.run(['cc', '-shared', '-fPIC', '-o', str(t / 'procs.so'), str(t / 'procs.c'), '-ldl'], check=True)

        def run(sox, args, out, threads=None, mask=None, cores=False, tier={}):
            env = {k: v for k, v in os.environ.items() if not k.startswith(('OMP_', 'SOX_'))}
            env.update(tier)
            env['LC_ALL'] = 'C'
            cmd = [str(sox)]
            if threads is not None:
                cmd += ['-V3', '--multi-threaded']
                env['OMP_NUM_THREADS'] = str(threads)
                if mask is None:
                    env.update(LD_PRELOAD=str(t / 'procs.so'), TEST_PROCS='64')
                    if cores: env['TEST_CORES'] = '16'
            if a.tsan:
                env.update(OMP_TOOL_LIBRARIES=a.tsan, TSAN_OPTIONS='ignore_noninstrumented_modules=1 exitcode=66')
            out.unlink(missing_ok=True)
            q = subprocess.run(cmd + [str(x) for x in args], env=env, capture_output=True,
                               preexec_fn=(lambda: os.sched_setaffinity(0, mask)) if mask else None)
            err = q.stderr.decode('utf-8', 'replace')
            m = re.search(r'native DSD \w+: (\d+) thread', err)
            dig = hashlib.sha256(out.read_bytes()).hexdigest() if out.exists() else '-'
            if a.tsan and 'WARNING: ThreadSanitizer' in err:
                return 66, dig, int(m[1]) if m else None, err[err.index('WARNING: ThreadSanitizer'):][:4000] + err[-400:]
            return q.returncode, dig, int(m[1]) if m else None, err

        def check(name, args, out, tasks, threads, masks=(), cores=False):
            """tasks: 0 means serial, None unknown; otherwise all threads are used."""
            nonlocal bad, cases
            if a.only not in name: return
            args = [*args[:-1], out] if args[-1] is None else [out if x is None else x for x in args]
            rc, want, _, err = run(a.sox, args, out)
            if rc or want == '-':
                print(f'FAIL {name} serial rc={rc}\n{err if a.tsan else err[-400:]}'); bad += 1; return
            if a.reference:
                rc, got, _, err = run(a.reference, args, out)
                cases += 1
                if rc or got != want:
                    print(f'FAIL {name} differs from the reference rc={rc}\n{err if a.tsan else err[-400:]}'); bad += 1
            for n in threads:
                rc, got, used, err = run(a.sox, args, out, n, cores=cores)
                cases += 1
                expect = used if tasks is None else n if tasks else 1
                if rc or got != want or used != expect:
                    print(f'FAIL {name} threads={n} rc={rc} identical={got == want} '
                          f'team={used} expected={expect}\n{err if a.tsan else err[-400:]}'); bad += 1
            for mask in masks:
                rc, got, used, err = run(a.sox, args, out, 16, mask)
                cases += 1
                expect = min(16, len(mask))
                if rc or got != want or used != expect:
                    print(f'FAIL {name} mask={sorted(mask)} rc={rc} identical={got == want} '
                          f'team={used} expected={expect}\n{err if a.tsan else err[-400:]}'); bad += 1

        cpus = sorted(os.sched_getaffinity(0))
        masks = [set(cpus[:1])] + ([set(cpus[:2])] if len(cpus) > 1 else []) + [set(cpus)]
        pcm = {}
        for ch, hz in itertools.product((1, 2, 6), (44100, 48000)):
            pcm[ch, hz] = t / f'in{ch}.{hz}.wav'
            wav24(pcm[ch, hz], ch, int(hz * a.seconds / (1 if ch < 6 else 2)), hz, ch * hz)
        some = THREADS if a.full else (1, 2, 5, 16)
        for r, ch in itertools.product(RATES, (1, 2, 6)):
            if not a.full and ch == 6 and r > 2: continue
            hz = 2822400 * r
            check(f'encode dsd{64*r} {ch}ch', ['--precision', '64', pcm[ch, 44100], '-r', hz, None],
                  t / 'o.dsf', 2 * ch, some, masks if ch == 2 else ())
        for ch in (1, 2, 6):
            # native samples per source frame are not a multiple of eight
            check(f'encode dff 48k {ch}ch', ['--precision', '64', pcm[ch, 48000], '-r', 5644800, None],
                  t / 'o.dff', 2 * ch, some)
        for prof, workers in (('sdm10', None), *itertools.product(('sdm7', 'sdm12'), (0, 1, 2, 3))):
            extra = [] if workers is None else [f'--{prof}-workers', workers]
            check(f'encode {prof} 2ch workers={workers}', ['--precision', '64', *extra, '--encode', prof,
                  pcm[2, 44100], '-r', 2822400, None], t / 'o.dsf', 4, some, cores=bool(workers))
        for r in RATES if a.full else (1, 8):
            check(f'encode auto headroom dsd{64*r}', ['--precision', '64', '--auto-headroom',
                  pcm[2, 48000], '-r', 2822400 * r, None], t / 'o.dsf', 4, some)
        dsd = {}
        for r, ch in itertools.product(RATES, (1, 2, 6)):
            dsd[r, ch] = t / f'd{r}.{ch}.dsf'
            rc, dig, _, err = run(a.sox, ['--precision', '64', pcm[ch, 44100], '-r', 2822400 * r, dsd[r, ch]], dsd[r, ch])
            if rc: raise RuntimeError(err)
        for r, ch, prof in itertools.product(RATES, (1, 2, 6), ('mastering', 'wideband')):
            if not a.full and (ch == 6 and r > 2 or prof == 'wideband' and r != 1): continue
            check(f'decode {prof} dsd{64*r} {ch}ch', ['--precision', '64', '--decode', prof, dsd[r, ch],
                  '-r', 48000, *F64, None], t / 'o.wav', ch, some, masks if ch == 2 else ())
        check('decode identity SRC', ['--precision', '64', dsd[1, 2], '-r', 88200, *F64, None], t / 'o.wav', 2, some)
        for r, s in ((1, 4), (4, 1), (1, 16), (8, 2)):
            check(f'transcode dsd{64*r} to dsd{64*s}', ['--precision', '64', dsd[r, 2], '-r', 2822400 * s, None],
                  t / 'o.dsf', 6, some)
        check('transcode auto headroom', ['--precision', '64', '--auto-headroom', dsd[1, 2], '-r', 5644800, None],
              t / 'o.dsf', 6, some)
        def tiers(name, args, out, base, others):
            """The same bytes with every setting in others, serial and threaded."""
            nonlocal bad, cases
            if a.only not in name: return
            rc, want, _, err = run(a.sox, args, out, tier=base)
            if rc:
                print(f'SKIP {name}: {err.strip()[-200:]}'); return
            if a.reference:
                cases += 1
                rc, got, _, err = run(a.reference, args, out, tier=base)
                if rc or got != want: print(f'FAIL {name} differs from the reference'); bad += 1
            for tier, n in itertools.product(others, (None, 16)):
                rc, got, _, err = run(a.sox, args, out, n, tier={**base, **tier})
                cases += 1
                if rc or got != want:
                    print(f'FAIL {name} {tier} threads={n} rc={rc}\n{err[-400:]}'); bad += 1
        lanes = [{'SOX_DSD_SDM_LANES': v} for v in ('avx2', 'avx512')]
        cascade = [{'SOX_DSD_CASCADE': v} for v in ('avx2', 'avx512')]
        for r, ch in itertools.product(RATES, (1, 2, 6) if a.full else (1, 2)):
            tiers(f'tiers encode dsd{64*r} {ch}ch', ['--precision', '64', pcm[ch, 44100], '-r', 2822400 * r,
                  t / 'o.dsf'], t / 'o.dsf', {'SOX_DSD_SDM_LANES': '0'}, lanes)
        for r, prof, fir in itertools.product(RATES, ('mastering', 'wideband'),
                                              (None, 'scalar', 'sse2', 'avx1', 'avx2', 'avx512')):
            if not a.full and prof == 'wideband' and r not in (1, 16): continue
            base = {'SOX_DSD_CASCADE': '0', **({'SOX_DSD_KERNEL_FIR': fir} if fir else {})}
            tiers(f'tiers decode {prof} dsd{64*r} fir={fir}', ['--precision', '64', '--decode', prof, dsd[r, 2],
                  '-r', 48000, *F64, t / 'o.wav'], t / 'o.wav', base, cascade)
        # The standard route: OpenMP workers in the effects chain.
        # Long enough for every worker to end its start edge.
        wav24(t / 'long.wav', 6, 4410, 44100, 5)
        rc, _, _, err = run(a.sox, [t / 'long.wav', '-r', 11289600, t / 'long.dsf'], t / 'long.dsf')
        if rc: raise RuntimeError(err)
        check('standard transcode long 6ch', [t / 'long.dsf', '-r', 5644800, None], t / 'o.dsf', None, some)
        for ch in (2, 6):
            check(f'standard encode {ch}ch', [pcm[ch, 44100], '-r', 2822400, None], t / 'o.dsf', None, some)
            check(f'standard decode {ch}ch', [dsd[1, ch], '-b', 24, '-r', 48000, None], t / 'o.wav', None, some)
            check(f'standard transcode {ch}ch', [dsd[1, ch], '-r', 5644800, None], t / 'o.dsf', None, some)
            check(f'standard rate {ch}ch', ['-D', pcm[ch, 44100], '-r', 96000, None], t / 'o.wav', None, some)
    print(f'{"FAIL" if bad else "PASS"} DSD threads: {cases} runs, {bad} failed')
    return bool(bad)


if __name__ == '__main__':
    sys.exit(main())
