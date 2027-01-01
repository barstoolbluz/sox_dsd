#!/usr/bin/env python3
"""OI-W10-16: a memory refusal at any point leaves an existing output alone.

Links a disposable sox from a configured static build with a copy of
src/libsox_i.c whose ledger can refuse the N-th claim, and a copy of
src/formats.c whose writer can change the endpoint rate at start. Nothing of
this is in a production build. For every route the first run records each
claim with its call stack and whether the output was already open. Then one
claim of every distinct stack is refused (its first and its last), with an
existing and with an absent output. A refused job must return 2, keep the
bytes and the inode of the existing file, create nothing otherwise and leave
no other file."""
import argparse, collections, hashlib, os, pathlib, re, shutil, subprocess, sys, tempfile

HOOK = r'''
#include <execinfo.h>
#include <dirent.h>
static int late_output_open(void)
{
  static int open_now;
  const char *dir=getenv("TEST_OUTDIR");
  DIR *d;struct dirent *e;
  if (open_now || !dir || !(d=opendir("/proc/self/fd"))) return open_now;
  while ((e=readdir(d))) {
    char p[64],to[4096];ssize_t n;
    snprintf(p,sizeof(p),"/proc/self/fd/%.40s",e->d_name);
    n=readlink(p,to,sizeof(to)-1);
    if (n>0 && (size_t)n>strlen(dir) && !strncmp(to,dir,strlen(dir))) open_now=1;
  }
  closedir(d);
  return open_now;
}
static int late_refusal(void)
{
  static atomic_int count;
  const char *want=getenv("TEST_REFUSE"),*log=getenv("TEST_CLAIMS");
  int n=atomic_fetch_add(&count,1)+1;
  if (log) {
    static FILE *f;
    static atomic_flag busy=ATOMIC_FLAG_INIT;
    void *at[24];int i,k=backtrace(at,24);
    while (atomic_flag_test_and_set(&busy));
    if (!f) f=fopen(log,"w");
    if (f) {
      fprintf(f,"%d %d",n,late_output_open());
      for (i=1;i<k;++i) fprintf(f," %p",at[i]);
      fputc('\n',f);
    }
    atomic_flag_clear(&busy);
  }
  return want && atoi(want)==n;
}
'''
# The OI-W10-16 paths, by functions in the stack of a claim.
PATHS = [
    ('SRC FIFO growth and pair-work output FIFOs', r'stage_reserve|rate_f64_input|pair_work_reserve'),
    ('final queue holdback', r'lsx_rate_f64_available|rate_f64_finish'),
    ('reference FIFOs', r'reference_\w*(append|write|push|reserve|put)|lsx_dsdpcm_\w+'),
    ('encoder and predictive pools', r'spec_create|pool_create|spec_\w*alloc|beam12|sdm7_stream|sdm12_stream'),
    ('native runners', r'dsd_run_native_\w+'),
    ('later serial input and chain transitions', r'open_read|sox_open_read|advance_eff_chain|dsd_adapter|sox_add_effect|add_effects|create_user_effects'),
    ('memory-backed file growth', r'dsd_disk_reserve|lsx_dsd_output_reserve|lsx_dsd_codec_output_reserve|dsd_file_check_extent|dsd_job_disk_files|spool_reserve'),
    ('direct-decoder probe', r'direct_decode_memory_admit'),
]


def build(source, bdir, tmp):
    text = (source / 'src/libsox_i.c').read_text()
    anchor = 'int lsx_dsd_memory_refuse(void)\n'
    assert text.count(anchor) == 1
    text = text.replace(anchor, HOOK + anchor)
    text, n = re.subn(r'  return ok\?1:mem_refuse\(\);', '  if (ok && late_refusal()) ok=0;\n  return ok?1:mem_refuse();', text)
    assert n >= 5, n
    (tmp / 'claims.c').write_text(text)
    text = (source / 'src/formats.c').read_text()
    anchor = '  if (sox_checkformat(ft) != SOX_SUCCESS) {\n    lsx_fail("bad format for output file'
    assert text.count(anchor) == 1
    (tmp / 'endpoint.c').write_text(text.replace(anchor, '  if (getenv("TEST_ENDPOINT")) ft->signal.rate += 1;\n' + anchor))
    flags = ['-g', '-O1', '-fno-pie', '-fopenmp', '-DHAVE_CONFIG_H', f'-I{bdir}/src', f'-I{source}/src', '-w']
    for name in ('claims', 'endpoint'):
        subprocess.run(['gcc', *flags, '-c', str(tmp / f'{name}.c'), '-o', str(tmp / f'{name}.o')], check=True)
    # The first definitions win over the archive members.
    (tmp / 'libs.mk').write_text('include Makefile\nlate-refusal-libs:\n\t@echo LIBS $(sox_LDADD) $(LIBS)\n')
    libs = subprocess.run(['make', '-s', '-f', str(tmp / 'libs.mk'), 'late-refusal-libs'], cwd=bdir / 'src',
                          check=True, capture_output=True, text=True).stdout
    libs = re.findall(r'(?<!\S)-[lL]\S+', re.search(r'^LIBS (.*)$', libs, re.M)[1])
    subprocess.run(['bash', '../libtool', '--silent', '--tag=CC', '--mode=link', 'gcc', '-fopenmp', '-no-pie',
                    '-Wl,--allow-multiple-definition', '-o', str(tmp / 'sox'), 'sox_ng.o', 'coremath/exp10.o',
                    str(tmp / 'claims.o'), str(tmp / 'endpoint.o'), 'libsox_ng.la', *libs], cwd=bdir / 'src', check=True)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--source', type=pathlib.Path, required=True)
    p.add_argument('--build', type=pathlib.Path, required=True, help='configured static build directory')
    p.add_argument('--scratch', type=pathlib.Path, help='disk-backed directory')
    p.add_argument('--memory', type=pathlib.Path, default=pathlib.Path('/dev/shm'), help='tmpfs directory')
    p.add_argument('--only', default='')
    a = p.parse_args()
    source, bdir = a.source.resolve(), a.build.resolve()
    bad = trials = 0
    late_paths = collections.Counter(); all_paths = collections.Counter()
    with tempfile.TemporaryDirectory(dir=a.scratch) as td, tempfile.TemporaryDirectory(dir=a.memory) as md:
        t, shm = pathlib.Path(td), pathlib.Path(md)
        (t / 'bin').mkdir(); build(source, bdir, t / 'bin')
        sox = t / 'bin/sox'; plain = bdir / 'src/sox'
        env0 = {k: v for k, v in os.environ.items() if not k.startswith(('SOX_', 'OMP_', 'TEST_'))}
        env0['LC_ALL'] = 'C'

        def make(*args):
            subprocess.run([str(plain), '-R', *map(str, args)], check=True, env=env0, capture_output=True)
        make('-n', '-r', 44100, '-c', 2, '-b', 24, t / 'in.wav', 'synth', .2, 'sine', 997, 'vol', .25)
        make(t / 'in.wav', t / 'mono.wav', 'remix', 1)
        make('--precision', 64, t / 'in.wav', '-r', 2822400, t / 'a.dsf')
        make('--precision', 64, t / 'in.wav', '-r', 2822400, t / 'b.dff')
        f64 = ['-t', 'wav', '-e', 'floating-point', '-b', 64]
        A, B, W = t / 'a.dsf', t / 'b.dff', t / 'in.wav'
        routes = [
            ('decode wav 48k', [A, '-b', 24, '-r', 48000, None], 'wav', []),
            ('decode wav identity', [A, '-b', 24, '-r', 88200, None], 'wav', []),
            ('decode flac 48k', [A, '-b', 24, '-r', 48000, None], 'flac', []),
            ('decode vorbis', [A, '-r', 48000, None], 'ogg', []),
            ('decode w64', [A, '-b', 24, '-r', 48000, None], 'w64', []),
            ('decode raw', [A, '-b', 24, '-r', 48000, None], 'raw', []),
            ('decode effects', [A, '-b', 24, '-r', 48000, None], 'wav', ['highpass', 20, 'gain', -1]),
            ('decode norm spool', ['--temp', shm, A, '-b', 24, '-r', 48000, None], 'wav', ['gain', '-n', -1]),
            ('standard threads', ['--multi-threaded', A, '-b', 24, '-r', 48000, None], 'wav', []),
            ('standard adapter threads', ['--multi-threaded', '-m', A, B, '-b', 24, '-r', 48000, None], 'wav', []),
            ('serial inputs', [A, A, '-b', 24, '-r', 48000, None], 'wav', []),
            ('chain transition', [A, '-b', 24, '-r', 48000, None], 'wav', ['trim', 0, .05, ':', 'trim', 0, .05]),
            ('encode', [W, '-r', 2822400, None], 'dsf', []),
            ('encode auto', ['--auto-headroom', '--temp', shm, W, '-r', 5644800, None], 'dff', []),
            ('encode sdm7 workers', ['--sdm7-workers', 1, '--encode', 'sdm7', W, '-r', 2822400, None], 'dsf', []),
            ('encode sdm12 workers', ['--sdm12-workers', 1, '--encode', 'sdm12', W, '-r', 2822400, None], 'dsf', []),
            ('transcode', [A, '-r', 5644800, None], 'dsf', []),
            ('repack', [A, None], 'dff', []),
            ('f64 encode', ['--precision', 64, W, '-r', 2822400, None], 'dsf', []),
            ('f64 encode dsd1024', ['--precision', 64, W, '-r', 45158400, None], 'dsf', []),
            ('f64 encode auto', ['--precision', 64, '--auto-headroom', '--temp', shm, W, '-r', 2822400, None], 'dff', []),
            ('f64 encode sdm7 workers', ['--precision', 64, '--sdm7-workers', 1, '--encode', 'sdm7', W, '-r', 2822400, None], 'dsf', []),
            ('f64 decode', ['--precision', 64, B, '-r', 48000, *f64, None], 'wav', []),
            ('f64 transcode', ['--precision', 64, A, '-r', 5644800, None], 'dsf', []),
            ('f64 graph decode flac', ['--precision', 64, A, '-r', 44100, '-b', 16, None], 'flac',
             ['highpass', 20, 'rate', 48000, 'remix', 1, 2, 1, 'fade', 0.01]),
            ('f64 graph encode', ['--precision', 64, W, '-r', 2822400, None], 'dsf', ['rate', 48000, 'bass', 3]),
            ('f64 graph transcode', ['--precision', 64, A, '-r', 5644800, None], 'dsf', ['gain', -1, 'treble', 2]),
            ('f64 graph pcm', ['--precision', 64, W, '-b', 16, None], 'w64', ['pad', 0, .1, 'dither', '-s']),
            ('f64 graph auto', ['--precision', 64, '--auto-headroom', '--temp', shm, W, '-r', 2822400, None], 'dff',
             ['bass', 3]),
            ('f64 graph dop', ['--precision', 64, W, '-b', 24, None], 'wav', ['pcmdsd', 2822400, 'dop']),
            ('f64 decode float wavpack', ['--precision', 64, A, '-r', 48000, '-e', 'floating-point', None], 'wv', []),
            ('f64 encode threads', ['--multi-threaded', '--precision', 64, W, '-r', 2822400, None], 'dsf', []),
            ('f64 decode threads', ['--multi-threaded', '--precision', 64, A, '-r', 48000, *f64, None], 'wav', []),
        ]
        sentinel = b'previous destination\x00\xff\n'

        def run(route, outdir, existing, **env):
            args, ext, eff = route[1:]
            out = outdir / f'out.{ext}'
            shutil.rmtree(outdir, ignore_errors=True); outdir.mkdir()
            inode = None
            if existing:
                out.write_bytes(sentinel); out.chmod(0o640); inode = out.stat().st_ino
            q = subprocess.run([str(sox), '-R', *(str(out if x is None else x) for x in args), *map(str, eff)],
                               env=dict(env0, OMP_NUM_THREADS='2', TEST_OUTDIR=str(outdir), **env), capture_output=True)
            kept = out.exists() and out.read_bytes() == sentinel and out.stat().st_ino == inode
            return q.returncode, out, kept, sorted(x.name for x in outdir.iterdir()), q.stderr.decode('utf-8', 'replace')

        def judge(name, result, existing, good):
            nonlocal bad, trials
            trials += 1
            rc, out, kept, names, err = result
            if existing:
                ok = kept and names == [out.name] if rc == 2 else rc == 0 and hashlib.sha256(out.read_bytes()).digest() == good
            else:
                ok = names == [] if rc == 2 else rc == 0 and hashlib.sha256(out.read_bytes()).digest() == good
            if not ok:
                bad += 1
                print(f'FAIL {name} rc={rc} kept={kept} files={names}', *re.findall('sox FAIL.*', err)[:2], flush=True)
            return rc

        def symbols(addresses):
            hexes = sorted(addresses)
            if not hexes: return {}
            q = subprocess.run(['addr2line', '-f', '-i', '-a', '-e', str(sox), *hexes], capture_output=True, text=True).stdout
            names, cur = collections.defaultdict(list), None
            for line in q.splitlines():
                if line.startswith('0x'): cur = int(line, 16)
                elif cur is not None and not re.match(r'.*:(\d+|\?)( |$)', line): names[cur].append(line)
            return names

        for outroot, where in ((t / 'o', 'disk'), (shm / 'o', 'tmpfs')):
            for route in routes:
                name = f'{route[0]} [{where}]'
                if a.only not in name or (where == 'tmpfs' and route[0] not in
                        ('decode wav 48k', 'decode flac 48k', 'encode', 'f64 encode', 'f64 decode', 'f64 transcode')): continue
                log = t / 'claims'
                rc, out, _, _, err = run(route, outroot, True, TEST_CLAIMS=str(log))
                if rc:
                    print(f'FAIL {name} plain run rc={rc} {err[-300:]}'); bad += 1; continue
                good = hashlib.sha256(out.read_bytes()).digest()
                groups = {}
                lines = [l.split() for l in log.read_text().splitlines()]
                for l in lines:
                    key = tuple(l[2:]) + (l[1],)
                    g = groups.setdefault(key, [int(l[0]), int(l[0])]); g[1] = int(l[0])
                names = symbols({x for k in groups for x in k[:-1]})
                refused = 0
                for key, (first, last) in groups.items():
                    stack = ' '.join(f for x in key[:-1] for f in names.get(int(x, 16), []))
                    late = key[-1] == '1'
                    for path, pattern in PATHS:
                        if re.search(pattern, stack):
                            all_paths[path] += 1
                            if late: late_paths[path] += 1
                    for n in sorted({first, last}):
                        for existing in (True, False):
                            rc = judge(f'{name} claim {n} late={late} existing={existing} in {stack[:300]}',
                                       run(route, outroot, existing, TEST_REFUSE=str(n)), existing, good)
                            refused += rc == 2
                print(f'{name}: {len(lines)} claims, {len(groups)} sites, '
                      f'{sum(k[-1] == "1" for k in groups)} after the open, {refused} refusals', flush=True)
        for route in routes[:3]:
            if a.only and a.only not in 'endpoint': continue
            for existing in (True, False):
                r = run(route, t / 'o', existing, TEST_ENDPOINT='1')
                if judge(f'endpoint change at start: {route[0]} existing={existing}', r, existing, b'') != 2: bad += 1
    print('sites per OI-W10-16 path (before or after the open / after the open):')
    for path, _ in PATHS: print(f'  {path}: {all_paths[path]} / {late_paths[path]}')
    print(f'{"FAIL" if bad else "PASS"} late refusal: {trials} trials, {bad} failed')
    return bool(bad)


if __name__ == '__main__':
    sys.exit(main())
