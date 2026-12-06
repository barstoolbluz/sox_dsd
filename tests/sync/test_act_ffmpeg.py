#!/usr/bin/env python3
"""ACT/WAV autodetection, the input replay buffer and FFmpeg's stdin feeder.

The default suite needs no network and no installed FFmpeg: synthetic
fixtures and a deterministic FFmpeg stand-in exercise the detection rule,
the bounded information query and the lifecycle of the process that copies
stdin to FFmpeg. --repro also qualifies the real corpus against FFmpeg's
own PCM, so it needs the real FFmpeg on PATH. --libsox adds library-level
checks of stdin ownership and of memory-buffer input through ctypes.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import time
import uuid


ACT_FRAMES = {
    'REC01-2006.ACT': 236640,
    'REC01.act': 36720,
    'REC02-2006.ACT': 408000,
    'REC02.act': 57120,
    'REC03.act': 526320,
    'REC05.act': 1632000,
}
RAW16 = ['-t', 'raw', '-e', 'signed-integer', '-b', '16', '-L']


def run(cmd, env=None, ok=True, stdin=None, input=None, timeout=60):
    result = subprocess.run([str(x) for x in cmd], env=env, stdin=stdin,
                            input=input, capture_output=True, timeout=timeout)
    if (result.returncode == 0) != ok:
        raise AssertionError(f'{cmd}: exit {result.returncode}: '
                             f'{result.stderr[-2000:]!r}')
    return result


def detected(result, kind):
    marker = f"detected file format type `{kind}'".encode()
    if marker not in result.stderr:
        raise AssertionError(f'expected {kind}: {result.stderr[-2000:]!r}')
    if b'Illegal seek' in result.stderr:
        raise AssertionError(result.stderr)


def riff_wave(chunks):
    body = b'WAVE' + b''.join(
        tag + struct.pack('<I', len(data)) + data + b'\0' * (len(data) & 1)
        for tag, data in chunks)
    return b'RIFF' + struct.pack('<I', len(body)) + body


def pcm_wave(channels, rate, bits, frames, silent=False, junk=(), marker=True):
    # Deterministic nonzero low bits (including 32-bit data below the 16-bit
    # quantization step), so a silent precision regression cannot pass.
    payload = bytearray(frames * channels * (bits // 8))
    if not silent:
        for i in range(len(payload)):
            payload[i] = (i * 37 + 11) & 255
    fmt = struct.pack('<HHIIHH', 1, channels, rate,
                      rate * channels * (bits // 8), channels * (bits // 8), bits)
    chunks = [(b'JUNK', bytes(n)) for n in junk]
    chunks += [(b'fmt ', fmt), (b'data', bytes(payload))]
    buf = bytearray(riff_wave(chunks))
    if marker:
        buf[256] = 0x84
    return bytes(buf)


def act_recording(duration_ms, consistent=True):
    """An ACT-shaped file: the fake 8 kHz PCM header for the uncompressed
    size (8 bytes per millisecond), zeros, 0x84 at 256, the duration, then
    10-byte G.729 packets in 512-byte chunks. Only the stand-in decodes it."""
    data_size = 8 * duration_ms
    fmt = struct.pack('<HHIIHH', 1, 1, 8000, 16000, 2, 16)
    header = bytearray(512)
    header[:44] = (b'RIFF' + struct.pack('<I', data_size + 36) + b'WAVE' +
                   b'fmt ' + struct.pack('<I', 16) + fmt +
                   b'data' + struct.pack('<I', data_size))
    header[256] = 0x84
    stored = duration_ms if consistent else duration_ms + 1000
    minutes, rest = divmod(stored, 60000)
    header[257:264] = struct.pack('<HBI', rest % 1000, rest // 1000, minutes)
    packets = duration_ms // 10
    chunks = -(-packets // 51)
    payload = bytes((i * 89 + 7) & 255 for i in range(512 * chunks))
    return bytes(header) + payload


def wav_data(blob):
    if blob[:4] != b'RIFF' or blob[8:12] != b'WAVE':
        raise AssertionError('expected RIFF/WAVE')
    offset = 12
    while offset + 8 <= len(blob):
        tag, size = struct.unpack_from('<4sI', blob, offset)
        offset += 8
        if tag == b'data':
            if offset + size > len(blob):
                raise AssertionError('short PCM fixture')
            return blob[offset:offset + size]
        offset += size + (size & 1)
    raise AssertionError('no data chunk')


def verify_info(modes, path, kind, rate, channels, bits, frames=None, env=None):
    for mode in modes:
        result = run([*mode, '-V4', path], env)
        detected(result, kind)
        for key, value in [('Channels', channels), ('Sample Rate', rate),
                           ('Precision', f'{bits}-bit')]:
            lines = [line for line in result.stdout.splitlines()
                     if line.split(b':', 1)[0].strip() == key.encode()]
            if len(lines) != 1 or lines[0].split(b':', 1)[1].strip() != str(value).encode():
                raise AssertionError(f'{path}: expected {key}={value}: {result.stdout!r}')
        if run([*mode, '-t', path], env).stdout.strip() != kind.encode():
            raise AssertionError(f'{path}: incorrect -t')
        if frames is not None and run([*mode, '-s', path], env).stdout.strip() != str(frames).encode():
            raise AssertionError(f'{path}: incorrect frame count')


def decode(sox, path, out, kind, bits, env=None, how='file', filetype=None):
    """Decode path by name ('file'), through a pipe ('pipe') or as redirected
    stdin ('redirect'); return the raw output."""
    out.unlink(missing_ok=True)
    source = str(path) if how == 'file' else '-'
    cmd = [sox, '-D', '-V3', *(['-t', filetype] if filetype else []), source,
           '-t', 'raw', '-e', 'signed-integer', '-b', bits, '-L', out]
    if how == 'redirect':
        with open(path, 'rb') as stdin:
            result = run(cmd, env, stdin=stdin)
    else:
        result = run(cmd, env, input=path.read_bytes() if how == 'pipe' else None)
    if not filetype:
        detected(result, kind)
    return out.read_bytes()


def refused(sox, path, out, env=None):
    """A pipe that could be ACT or WAV must fail with nothing written."""
    out.unlink(missing_ok=True)
    result = run([sox, '-D', '-', *RAW16, out], env, ok=False,
                 input=path.read_bytes())
    if b"is ACT or WAV" not in result.stderr or out.exists():
        raise AssertionError(f'{path}: ambiguous pipe not refused: {result.stderr!r}')


def verify_wav(sox, modes, path, rate, channels, bits, frames, root, env=None,
               ways=('file', 'pipe', 'redirect')):
    verify_info(modes, path, 'wav', rate, channels, bits, frames, env)
    want = wav_data(path.read_bytes())
    for how in ways:
        actual = decode(sox, path, root / 'decoded.raw', 'wav', bits, env, how)
        if actual != want:
            raise AssertionError(f'{path} ({how}): PCM changed: '
                                 f'{len(actual)} versus {len(want)} bytes')
    return {'kind': 'wav', 'name': path.name, 'rate': rate, 'channels': channels,
            'bits': bits, 'frames': frames, 'ways': list(ways),
            'pcm_sha256': hashlib.sha256(want).hexdigest()}


def verify_replay_buffer(sox, root, ffmpeg_enabled):
    """WAV over a pipe whose first chunks end before, at, and after the end
    of the autodetection probe, and skips after the probe is used up."""
    probe = 264 if ffmpeg_enabled else 132
    pending = probe - 20          # after "RIFF", size, "WAVE" and a chunk header
    layouts = {
        'shorter': [pending - 40],
        'equal': [pending] if pending % 2 == 0 else [pending - 1],
        'longer': [pending + 1],
        'then-more': [pending + 7, 10, 2, 3],
    }
    results = []
    for name, junk in layouts.items():
        for marker in (False, True):
            path = root / f'junk-{name}{"-84" if marker else ""}.wav'
            path.write_bytes(pcm_wave(1, 8000, 16, 2048, junk=junk, marker=marker))
            want = wav_data(path.read_bytes())
            for how in ('pipe', 'file'):
                if decode(sox, path, root / 'junk.raw', 'wav', 16, how=how) != want:
                    raise AssertionError(f'{path} ({how}): PCM changed')
            results.append({'kind': 'replay-buffer', 'name': path.name, 'status': 'PASS'})
    return results


def mock_ffmpeg(root):
    # The stand-in requires the exact metadata limit and emits a small but
    # valid AU stream, or a large complete stream for conversion. When its
    # input is "-" it reads stdin: at least 1024 bytes before it answers an
    # information query, all of it after the output of a conversion (so
    # that the output can be read while it waits for input). It records what stdin
    # is (a file and its offset, or a pipe) and the bytes that arrived. It
    # can fail after writing a valid header and payload; that failure must
    # still be fatal.
    path = root / 'ffmpeg'
    path.write_text('''#!/usr/bin/env python3
import hashlib, json, os, stat, struct, sys
args = sys.argv[1:]
with open(os.environ['ACT_MOCK_LOG'], 'a') as f:
    f.write(json.dumps(args) + '\\n')
try:
    mode = os.fstat(0).st_mode
    stdin = (['file', os.lseek(0, 0, os.SEEK_CUR)] if stat.S_ISREG(mode)
             else ['pipe', None] if stat.S_ISFIFO(mode) else ['other', None])
except OSError:
    stdin = ['closed', None]
limited = '-frames:a' in args
got = b''

def read_stdin(enough):
    global got
    if args[args.index('-i') + 1] == '-':
        while len(got) < enough:
            part = os.read(0, 65536)
            if not part:
                break
            got += part
    with open(os.environ['ACT_MOCK_LOG'] + '.stdin', 'a') as f:
        f.write(json.dumps(stdin + [len(got), hashlib.sha256(got).hexdigest()]) + '\\n')

if limited:
    read_stdin(1024)
if limited and args[args.index('-frames:a')+1] != '1':
    sys.exit(91)
status = os.environ.get('ACT_MOCK_STATUS', '0')
if status == 'empty':
    sys.exit(7)
if status == 'bad-header':
    sys.stdout.buffer.write(b'not AU')
    sys.exit(0)
frames = 160 if limited else 32768
pcm = struct.pack('>h', 12345) * frames
sys.stdout.buffer.write(struct.pack('>6I', 0x2e736e64, 32, 0xffffffff, 3, 8000, 1)
                        + b'\\0' * 8 + pcm)
sys.stdout.buffer.flush()
if not limited:
    read_stdin(float('inf'))
sys.exit(int(status))
''')
    path.chmod(0o755)
    env = os.environ.copy()
    log = root / 'mock-argv.jsonl'
    env.update(PATH=str(root) + os.pathsep + env.get('PATH', ''),
               ACT_MOCK_LOG=str(log), ACT_MOCK_STATUS='0')
    return env, log


def processes_with(marker):
    """PIDs of live processes whose environment carries marker (Linux)."""
    found = []
    for pid in os.listdir('/proc'):
        if pid.isdigit():
            try:
                with open(f'/proc/{pid}/environ', 'rb') as f:
                    if marker.encode() in f.read():
                        found.append(int(pid))
            except OSError:
                pass
    return found


def verify_open_writer(sox, act, env):
    """An information query on stdin must finish while the writer keeps
    stdin open, and leave no process behind."""
    if not os.path.isdir('/proc/self'):
        return {'kind': 'open-writer', 'status': 'SKIP (no /proc)'}
    marker = f'SOX_ACT_TEST_MARKER={uuid.uuid4().hex}'
    env = dict(env, SOX_ACT_TEST_MARKER=marker.split('=', 1)[1])
    with tempfile.TemporaryFile() as out, tempfile.TemporaryFile() as err:
        proc = subprocess.Popen([str(sox), '--i', '-t', '-'], stdin=subprocess.PIPE,
                                stdout=out, stderr=err, env=env)
        try:
            proc.stdin.write(act.read_bytes()[:4096])
            proc.stdin.flush()
            rc = proc.wait(timeout=20)
            time.sleep(0.3)
            survivors = processes_with(marker)
            out.seek(0)
            if rc or out.read().strip() != b'act' or survivors:
                err.seek(0)
                raise AssertionError(f'open writer: exit {rc}, survivors {survivors}: '
                                     f'{err.read()[-2000:]!r}')
        finally:
            proc.stdin.close()
            for pid in processes_with(marker):
                os.kill(pid, 9)
            proc.wait()
    return {'kind': 'open-writer', 'status': 'PASS'}


LIBRARY_CHECK = r'''
import ctypes, os, sys
lib = ctypes.CDLL(sys.argv[1])
lib.sox_open_read.restype = ctypes.c_void_p
lib.sox_open_read.argtypes = [ctypes.c_char_p, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_char_p]
lib.sox_read.restype = ctypes.c_size_t
lib.sox_read.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t]
lib.sox_close.argtypes = [ctypes.c_void_p]
assert lib.sox_init() == 0
before = os.fstat(0)
buf = (ctypes.c_int32 * 4096)()
for attempt in range(3):
    ft = lib.sox_open_read(b'-', None, None, b'act')
    if not ft:
        sys.exit(f'open {attempt} failed: is stdin still reserved?')
    total = 0
    while True:
        n = lib.sox_read(ft, buf, 4096)
        if n == 0:
            break
        total += n
    if total == 0:
        sys.exit(f'open {attempt}: no samples')
    if lib.sox_close(ft) != 0:
        sys.exit(f'close {attempt} failed')
    after = os.fstat(0)
    if (after.st_dev, after.st_ino) != (before.st_dev, before.st_ino):
        sys.exit('descriptor 0 was replaced')
try:
    pid, status = os.waitpid(-1, os.WNOHANG)
    sys.exit(f'an unreaped child remains: {pid}')
except ChildProcessError:
    pass
print('ok')
'''


MEMORY_CHECK = r'''
import ctypes, struct, sys
lib = ctypes.CDLL(sys.argv[1])
lib.sox_open_mem_read.restype = ctypes.c_void_p
lib.sox_open_mem_read.argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p,
                                  ctypes.c_void_p, ctypes.c_char_p]
lib.sox_read.restype = ctypes.c_size_t
lib.sox_read.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t]
lib.sox_close.argtypes = [ctypes.c_void_p]
assert lib.sox_init() == 0
data = open(sys.argv[2], 'rb').read()
pcm = bytes.fromhex(sys.argv[3])
mem = ctypes.create_string_buffer(data, len(data))
ft = lib.sox_open_mem_read(mem, len(data), None, None, None)
if not ft:
    sys.exit('memory open failed')
buf = (ctypes.c_int32 * (len(pcm) // 2 + 16))()
n = lib.sox_read(ft, buf, len(buf))
lib.sox_close(ft)
got = struct.pack('<%dh' % n, *(buf[i] >> 16 for i in range(n)))
print('ok' if got == pcm else f'PCM differs: {n} samples')
'''


STDIO_CHECK = r'''
import ctypes, os, sys
lib = ctypes.CDLL(sys.argv[1])
libc = ctypes.CDLL(None)
lib.sox_open_read.restype = ctypes.c_void_p
lib.sox_open_read.argtypes = [ctypes.c_char_p, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_char_p]
lib.sox_read.restype = ctypes.c_size_t
lib.sox_read.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t]
lib.sox_close.argtypes = [ctypes.c_void_p]
libc.fgets.restype = ctypes.c_char_p
libc.fgets.argtypes = [ctypes.c_char_p, ctypes.c_int, ctypes.c_void_p]
assert lib.sox_init() == 0
how, filetype = sys.argv[2], sys.argv[3].encode() or None
buf = (ctypes.c_int32 * 4096)()

def read_all():
    ft = lib.sox_open_read(b'-', None, None, filetype)
    if not ft:
        return None
    total = 0
    while True:
        n = lib.sox_read(ft, buf, 4096)
        if not n:
            break
        total += n
    lib.sox_close(ft)
    return total

if how == 'sequence':        # two streams, one after the other
    print(read_all(), read_all())
elif how == 'after-fgets':   # the caller has read a line through stdio
    line = ctypes.create_string_buffer(100)
    libc.fgets(line, 100, ctypes.c_void_p.in_dll(libc, 'stdin'))
    print(read_all())
elif how == 'failed-open':   # the first decoder fails; stdin is free again
    os.environ['ACT_MOCK_STATUS'] = 'empty'
    first = read_all()
    os.environ['ACT_MOCK_STATUS'] = '0'
    print(first, read_all())
'''


REPLAY_CHECK = r'''
import ctypes, sys
lib = ctypes.CDLL(sys.argv[1])
lib.sox_open_read.restype = ctypes.c_void_p
lib.sox_open_read.argtypes = [ctypes.c_char_p, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_char_p]
lib.sox_close.argtypes = [ctypes.c_void_p]
for name in ('lsx_readbuf', 'lsx_readbuf_rewind'):
    getattr(lib, name).restype = ctypes.c_size_t
    getattr(lib, name).argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_size_t]
lib.lsx_unreadbuf.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_size_t]
lib.lsx_seeki.argtypes = [ctypes.c_void_p, ctypes.c_int64, ctypes.c_int]
assert lib.sox_init() == 0
data = bytes.fromhex(sys.argv[3])

def read(ft, n):
    buf = ctypes.create_string_buffer(n)
    got = lib.lsx_readbuf(ft, buf, n)
    return buf.raw[:got]

def check(what, got, want):
    if got != want:
        sys.exit(f'{what}: {got[:16].hex()} != {want[:16].hex()}')

# From a pipe: the replay buffer is the only copy of what was given back.
ft = lib.sox_open_read(b'-', None, None, b'wav')
assert ft
# A rewind that the buffer already covers keeps all of it.
lib.lsx_unreadbuf(ft, read(ft, 300), 300)
probe = ctypes.create_string_buffer(264)
n = lib.lsx_readbuf_rewind(ft, probe, 264)
check('rewind', probe.raw[:n], data[:264])
check('after rewind', read(ft, 300), data[:300])
# Giving back more than the room before the pending bytes.
check('read', read(ft, 4), data[300:304])
lib.lsx_unreadbuf(ft, data[300:304], 4)
check('read 2', read(ft, 2), data[300:302])
lib.lsx_unreadbuf(ft, b'XYZ', 3)
check('new buffer', read(ft, 8), b'XYZ' + data[302:307])
# A forward seek on a pipe skips the pending bytes first.
back = read(ft, 10)
check('read 3', back, data[307:317])
lib.lsx_unreadbuf(ft, back, 10)
assert lib.lsx_seeki(ft, 4, 1) == 0
check('pipe seek', read(ft, 8), data[311:319])
lib.sox_close(ft)

# From a file: a seek counts from the logical position.
ft = lib.sox_open_read(sys.argv[2].encode(), None, None, b'wav')
assert ft
check('file read', read(ft, 10), data[:10])
lib.lsx_unreadbuf(ft, data[6:10], 4)
assert lib.lsx_seeki(ft, 2, 1) == 0
check('file seek', read(ft, 4), data[8:12])
lib.sox_close(ft)
print('ok')
'''


def verify_replay_calls(libsox, root):
    """The replay buffer functions, called directly as handlers do."""
    wav = pcm_wave(1, 8000, 16, 2048, marker=False)
    path = root / 'replay-calls.wav'
    path.write_bytes(wav)
    result = subprocess.run([sys.executable, '-c', REPLAY_CHECK, str(libsox), str(path),
                             wav_data(wav).hex()],
                            input=wav, capture_output=True, timeout=60)
    if result.returncode or result.stdout.strip() != b'ok':
        raise AssertionError(f'replay buffer calls: {result.stdout!r} {result.stderr[-2000:]!r}')
    return {'kind': 'replay-calls', 'status': 'PASS'}


CLOSE_CHECK = r'''
import ctypes, sys, time
lib = ctypes.CDLL(sys.argv[1])
lib.sox_open_read.restype = ctypes.c_void_p
lib.sox_open_read.argtypes = [ctypes.c_char_p, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_char_p]
lib.sox_read.restype = ctypes.c_size_t
lib.sox_read.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t]
lib.sox_close.argtypes = [ctypes.c_void_p]
assert lib.sox_init() == 0
ft = lib.sox_open_read(b'-', None, None, b'act')
assert ft
buf = (ctypes.c_int32 * 4096)()
total = 0
while total < 32768:
    n = lib.sox_read(ft, buf, 4096)
    assert n
    total += n
started = time.time()
result = lib.sox_close(ft)
print(result, time.time() - started < 1)
'''


def verify_library_close(libsox, act, env):
    """Closing an input whose decoder still waits for stdin, while the
    writer is idle, returns at once: the feeder is stopped first."""
    proc = subprocess.Popen([sys.executable, '-c', CLOSE_CHECK, str(libsox)], env=env,
                            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    try:
        proc.stdin.write(act.read_bytes())
        proc.stdin.flush()
        proc.wait(timeout=20)   # stdin stays open: the writer is idle
        out, err = proc.stdout.read(), proc.stderr.read()
    finally:
        proc.stdin.close()
        if proc.poll() is None:
            proc.kill()
            proc.wait()
    if out.strip() != b'0 True':
        raise AssertionError(f'close with an idle writer: {out!r} {err[-2000:]!r}')
    return {'kind': 'library-close-idle-writer', 'status': 'PASS'}


def verify_library_stdio(libsox, act, env, root):
    """Library opens of "-" take the bytes that stdio already holds, and a
    failed open leaves stdin free."""
    wav = pcm_wave(2, 44100, 16, 1024, marker=False)
    stdin_log = Path(env['ACT_MOCK_LOG'] + '.stdin')
    cases = [('sequence', '', wav + wav, '2048 2048'),
             ('after-fgets', '', b'HELLO preamble\n' + wav, '2048'),
             ('after-fgets', 'act', b'HELLO preamble\n' + act.read_bytes(), '32768'),
             ('failed-open', 'act', act.read_bytes(), 'None 32768')]
    for how, filetype, data, expected in cases:
        result = subprocess.run([sys.executable, '-c', STDIO_CHECK, str(libsox), how, filetype],
                                input=data, capture_output=True, env=env, timeout=60)
        if result.returncode or result.stdout.decode().strip() != expected:
            raise AssertionError(f'library {how} {filetype}: {result.stdout!r} '
                                 f'{result.stderr[-2000:]!r}')
        if how == 'after-fgets' and filetype:
            seen = json.loads(stdin_log.read_text().splitlines()[-1])
            if seen[2:] != [len(act.read_bytes()), hashlib.sha256(act.read_bytes()).hexdigest()]:
                raise AssertionError(f'library after fgets: FFmpeg got {seen[2]} bytes')
    return {'kind': 'library-stdio', 'cases': len(cases), 'status': 'PASS'}


def verify_memory(libsox, path):
    """A WAV in a memory buffer is read as WAV even with ACT's header bytes."""
    result = subprocess.run([sys.executable, '-c', MEMORY_CHECK, str(libsox), str(path),
                             wav_data(path.read_bytes()).hex()],
                            capture_output=True, timeout=60)
    if result.returncode or result.stdout.strip() != b'ok':
        raise AssertionError(f'memory-backed {path.name}: {result.stdout!r} {result.stderr[-2000:]!r}')
    return {'kind': 'memory-wav', 'name': path.name, 'status': 'PASS'}


def verify_library(libsox, act, env):
    """Repeated library opens of "-" through FFmpeg keep the caller's
    descriptor 0, release the stdin reservation and leave no children."""
    read_end, write_end = os.pipe()
    try:
        os.write(write_end, act.read_bytes()[:4096])
        os.close(write_end)
        write_end = None
        result = subprocess.run([sys.executable, '-c', LIBRARY_CHECK, str(libsox)],
                                stdin=read_end, capture_output=True, env=env, timeout=60)
    finally:
        os.close(read_end)
        if write_end is not None:
            os.close(write_end)
    if result.returncode or result.stdout.strip() != b'ok':
        raise AssertionError(f'library stdin ownership: {result.stdout!r} {result.stderr[-2000:]!r}')
    return {'kind': 'library-stdin', 'opens': 3, 'status': 'PASS'}


def verify_synthetic(sox, modes, root, libsox):
    results = []
    ffmpeg_enabled = b'Format: ffmpeg' in subprocess.run(
        [str(sox), '--help-format', 'act'], capture_output=True, timeout=30).stdout
    env, log = mock_ffmpeg(root) if ffmpeg_enabled else (None, None)
    # The 8 kHz mono 16-bit complete PCM file shares every byte of the ACT
    # signature (including the zero pad and marker); its data chunk fits.
    for name, rate, channels, bits, silence in [
            ('32-stereo.wav', 88200, 2, 32, False),
            ('16-stereo', 44100, 2, 16, False),
            ('8k-nonzero-prefix', 8000, 1, 16, False)]:
        path = root / name
        path.write_bytes(pcm_wave(channels, rate, bits, 1024, silence))
        results.append(verify_wav(sox, modes, path, rate, channels, bits, 1024, root, env))
    collision = root / 'act-prefix-but-complete'
    collision.write_bytes(pcm_wave(1, 8000, 16, 1024, True))
    results.append(verify_wav(sox, modes, collision, 8000, 1, 16, 1024, root, env,
                              ways=('file', 'redirect') if ffmpeg_enabled
                              else ('file', 'pipe', 'redirect')))
    if libsox:
        results.append(verify_memory(libsox, collision))
    short = root / 'act-prefix-short'      # shorter than ACT's 512-byte header
    short.write_bytes(pcm_wave(1, 8000, 16, 4096, True)[:500])
    verify_info(modes, short, 'wav', 8000, 1, 16, env=env)
    results += verify_replay_buffer(sox, root, ffmpeg_enabled)
    if libsox:
        results.append(verify_replay_calls(libsox, root))
    if not ffmpeg_enabled:
        results.append({'kind': 'ffmpeg', 'status': 'SKIP (not configured)'})
        return results
    if log.exists():
        raise AssertionError('native WAV launched FFmpeg')

    # The collision cannot be told from ACT on a pipe: refuse it, and read
    # it exactly when its type is given.
    refused(sox, collision, root / 'refused.raw', env)
    if decode(sox, collision, root / 'given.raw', 'wav', 16, env, 'pipe', 'wav') != wav_data(collision.read_bytes()):
        raise AssertionError('-t wav on a pipe changed the PCM')
    results.append({'kind': 'ambiguous-pipe', 'status': 'PASS'})

    act = root / "speech o'hare ;$sample"
    act.write_bytes(act_recording(4590))
    verify_info(modes, act, 'act', 8000, 1, 16, env=env)
    calls = [json.loads(line) for line in log.read_text().splitlines()]
    if len(calls) != 2 * len(modes) or any(
            a[a.index('-i')+1] != str(act) or a[a.index('-frames:a')+1] != '1'
            for a in calls):
        raise AssertionError(f'info argv changed or not bounded: {calls!r}')
    want = struct.pack('<h', 12345) * 32768
    stdin_log = Path(str(log) + '.stdin')
    blob = act.read_bytes()
    for how in ('file', 'pipe', 'redirect'):
        for filetype in (None, 'act'):
            if decode(sox, act, root / 'mock.raw', 'act', 16, env, how, filetype) != want:
                raise AssertionError(f'ACT {how}: conversion accidentally limited to metadata frame')
            last = json.loads(log.read_text().splitlines()[-1])
            if '-frames:a' in last or last[last.index('-i') + 1] != (str(act) if how == 'file' else '-'):
                raise AssertionError(f'ACT {how}: wrong decoder argv {last!r}')
            # A redirected file goes to FFmpeg itself, at the logical
            # position, so that FFmpeg can seek in it; a pipe goes through
            # the feeder.
            seen = json.loads(stdin_log.read_text().splitlines()[-1])
            whole = [len(blob), hashlib.sha256(blob).hexdigest()]
            if how == 'redirect' and seen != ['file', 0] + whole:
                raise AssertionError(f'ACT redirect (-t {filetype}): FFmpeg stdin {seen[:3]!r}')
            if how == 'pipe' and seen != ['pipe', None] + whole:
                raise AssertionError(f'ACT pipe (-t {filetype}): FFmpeg stdin {seen[:3]!r}')
    results.append({'kind': 'act-mock', 'status': 'PASS', 'frames': 32768,
                    'ways': ['file', 'pipe', 'redirect']})

    # FFmpeg ignores the other fmt fields and the RIFF size: so must we.
    for field, offset, value in [('byte-rate', 28, b'\x81'), ('block-align', 32, b'\x04'),
                                 ('channels', 22, b'\x02'), ('bits', 34, b'\x08'),
                                 ('format-tag', 20, b'\x02'), ('data-tag', 36, b'D'),
                                 ('riff-size-fits', 4, struct.pack('<I', 5112)),
                                 ('riff-size-zero', 4, bytes(4))]:
        variant = root / f'act-{field}'
        blob = bytearray(act.read_bytes())
        blob[offset:offset + len(value)] = value
        variant.write_bytes(blob)
        result = run([sox, '-D', '-V3', variant, *RAW16, root / 'variant.raw'], env)
        detected(result, 'act')
    results.append({'kind': 'act-header-variants', 'count': 8, 'status': 'PASS'})

    # On a pipe, ACT needs its duration to match its data size.
    odd = root / 'act-inconsistent'
    odd.write_bytes(act_recording(4590, consistent=False))
    refused(sox, odd, root / 'refused.raw', env)
    if decode(sox, odd, root / 'given.raw', 'act', 16, env, 'pipe', 'act') != want:
        raise AssertionError('-t act on a pipe failed')
    if decode(sox, odd, root / 'named.raw', 'act', 16, env, 'file') != want:
        raise AssertionError('named ACT with another duration failed')
    results.append({'kind': 'act-inconsistent-duration', 'status': 'PASS'})

    # The duration counts minutes too; a zero data size is not ACT.
    long_act = root / 'act-65s'
    long_act.write_bytes(act_recording(65000))
    if decode(sox, long_act, root / 'long.raw', 'act', 16, env, 'pipe') != want:
        raise AssertionError('ACT of 65 s on a pipe')
    blob = bytearray(act.read_bytes())
    blob[40:44] = bytes(4)
    blob[257:264] = bytes(7)
    empty = root / 'act-zero-size'
    empty.write_bytes(blob)
    refused(sox, empty, root / 'refused.raw', env)
    # On a pipe, a candidate shorter than ACT's 512-byte header is WAV, as
    # it is to FFmpeg.
    result = run([sox, '-V3', '-', '-n'], env, input=short.read_bytes())
    detected(result, 'wav')
    results.append({'kind': 'act-pipe-rule', 'status': 'PASS'})

    # A named input that cannot seek (a FIFO) goes through the feeder: FFmpeg
    # gets every byte, and nothing waits for a writer that has gone.
    if hasattr(os, 'mkfifo'):
        import threading
        fifo = root / 'act-fifo'
        os.mkfifo(fifo)

        def write_fifo():
            with open(fifo, 'wb') as f:   # waits for sox to open the FIFO
                f.write(act.read_bytes())
        writer = threading.Thread(target=write_fifo, daemon=True)
        writer.start()
        if decode(sox, fifo, root / 'fifo.raw', 'act', 16, env) != want:
            raise AssertionError('ACT through a named FIFO')
        writer.join(10)
        seen = json.loads(stdin_log.read_text().splitlines()[-1])
        if seen[:1] + seen[2:] != ['pipe', len(act.read_bytes()),
                                   hashlib.sha256(act.read_bytes()).hexdigest()]:
            raise AssertionError(f'named FIFO: FFmpeg stdin {seen[:3]!r}')
        fifo.unlink()
        results.append({'kind': 'act-fifo', 'status': 'PASS'})

    # Metadata opens must release the original probing FILE as well as the
    # decoder pipe. A low descriptor limit makes repeated leaks reproducible.
    if os.name == 'posix':
        import resource

        def limit_descriptors():
            soft, hard = resource.getrlimit(resource.RLIMIT_NOFILE)
            limit = 12 if soft == resource.RLIM_INFINITY else min(12, soft)
            resource.setrlimit(resource.RLIMIT_NOFILE, (limit, hard))

        result = subprocess.run([str(x) for x in [*modes[0], '-t', *([act] * 24)]],
                                env=env, capture_output=True, timeout=30,
                                preexec_fn=limit_descriptors)
        if result.returncode or result.stdout.splitlines() != [b'act'] * 24:
            raise AssertionError(f'repeated metadata opens leaked resources: {result.stderr!r}')
        results.append({'kind': 'repeated-info', 'opens': 24, 'descriptor_limit': 12, 'status': 'PASS'})

    # A RIFF AVI can also have 0x84 at offset 256. It must reach its own
    # handler, not the ACT handler, regardless of the filename extension.
    avi = root / 'avi-with-marker'
    blob = bytearray(512)
    blob[:12] = b'RIFF' + struct.pack('<I', 504) + b'AVI '
    blob[256] = 0x84
    avi.write_bytes(blob)
    verify_info(modes, avi, 'avi', 8000, 1, 16, env=env)
    results.append({'kind': 'avi-mock', 'status': 'PASS'})

    with open(act, 'rb') as stdin:
        result = run([sox, '--i', '-r', '-'], env, stdin=stdin)
    if result.stdout.strip() != b'8000':
        raise AssertionError(f'information query on redirected stdin: {result.stderr!r}')
    if json.loads(Path(str(log) + '.stdin').read_text().splitlines()[-1])[:2] != ['file', 0]:
        raise AssertionError('information query on redirected stdin: FFmpeg did not get the file')
    results.append({'kind': 'redirect-info', 'status': 'PASS'})

    results.append(verify_open_writer(sox, act, env))

    # FFmpeg that cannot be started: the open fails and the feeder is
    # collected.
    marker = uuid.uuid4().hex
    nowhere = root / 'no-ffmpeg'
    nowhere.mkdir()
    result = run([sox, '-D', '-', '-n'], dict(env, PATH=str(nowhere), SOX_ACT_TEST_MARKER=marker),
                 ok=False, input=act.read_bytes())
    time.sleep(0.3)
    if processes_with(marker):
        raise AssertionError('a feeder outlived an FFmpeg that could not start')
    results.append({'kind': 'no-ffmpeg', 'status': 'PASS'})
    if libsox:
        results.append(verify_library(libsox, act, env))
        results.append(verify_library_stdio(libsox, act, env, root))
        results.append(verify_library_close(libsox, act, env))

    # A stdin that cannot be read is fatal even when the decoder succeeds.
    # The write end of a pipe is neither seekable nor readable, so the
    # feeder copies it and fails.
    out = root / 'unreadable.raw'
    read_end, write_end = os.pipe()
    try:
        result = run([sox, '-D', '-t', 'act', '-', *RAW16, out], env, ok=False, stdin=write_end)
    finally:
        os.close(read_end)
        os.close(write_end)
    if b'copying standard input' not in result.stderr:
        raise AssertionError(f'stdin read failure not reported: {result.stderr!r}')
    results.append({'kind': 'feeder-failure', 'status': 'PASS'})

    # A feeder killed by something other than sox (the OOM killer, say)
    # cut FFmpeg's input short: that is a failure too (Linux).
    if os.path.isdir('/proc/self'):
        marker = uuid.uuid4().hex
        out = root / 'killed-feeder.raw'
        proc = subprocess.Popen([str(sox), '-D', '-t', 'act', '-', *RAW16, str(out)],
                                env=dict(env, SOX_ACT_TEST_MARKER=marker),
                                stdin=subprocess.PIPE, stderr=subprocess.PIPE)
        try:
            proc.stdin.write(act.read_bytes()[:1024])
            proc.stdin.flush()
            feeders = []
            for _ in range(200):
                feeders = [pid for pid in processes_with(marker) if pid != proc.pid and
                           open(f'/proc/{pid}/stat').read().split(')')[1].split()[1] == str(proc.pid) and
                           open(f'/proc/{pid}/cmdline', 'rb').read() ==
                           open(f'/proc/{proc.pid}/cmdline', 'rb').read()]
                if feeders:
                    break
                time.sleep(0.05)
            if len(feeders) != 1:
                raise AssertionError(f'feeder not found: {feeders!r}')
            time.sleep(0.3)
            os.kill(feeders[0], 9)
            rc = proc.wait(timeout=20)
            err = proc.stderr.read()
        finally:
            proc.stdin.close()
            if proc.poll() is None:
                proc.kill()
                proc.wait()
        if rc == 0 or b'copying standard input' not in err:
            raise AssertionError(f'killed feeder not reported: exit {rc}: {err[-2000:]!r}')
        results.append({'kind': 'feeder-killed', 'status': 'PASS'})

    for status in ('9', 'empty', 'bad-header'):
        env['ACT_MOCK_STATUS'] = status
        for mode in modes:
            result = run([*mode, '-V4', act], env, ok=False)
            if b'Input File' in result.stdout:
                raise AssertionError(f'failed child published metadata: {status}')
            if b'Illegal seek' in result.stderr:
                raise AssertionError(f'failed child misdiagnosed: {result.stderr!r}')
        for how in ('file', 'pipe'):
            out = root / f'failed-{status}-{how}.wav'
            cmd = [sox, '-D', act if how == 'file' else '-', out]
            run(cmd, env, ok=False, input=act.read_bytes() if how == 'pipe' else None)
            if out.exists():
                raise AssertionError(f'failed child published audio: {status} ({how})')
        results.append({'kind': 'child-failure', 'injected': status, 'status': 'PASS'})
    env['ACT_MOCK_STATUS'] = '0'
    return results


def verify_real(sox, modes, repro, root):
    results = []
    for name, rate, bits in [('s32-88k2-stereo.wav', 88200, 32),
                             ('s16-44k1-stereo.wav', 44100, 16)]:
        path = root / name
        shutil.copyfile(repro / name, path)
        results.append(verify_wav(sox, modes, path, rate, 2, bits, rate, root))
        path = root / (Path(name).stem + '-no-extension')
        shutil.copyfile(repro / name, path)
        results.append(verify_wav(sox, modes, path, rate, 2, bits, rate, root))

    def reference(path):
        return run(['ffmpeg', '-loglevel', 'error', '-nostdin', '-strict', '-2',
                    '-i', path, '-f', 's16le', '-acodec', 'pcm_s16le', '-']).stdout

    for name, frames in ACT_FRAMES.items():
        path = root / name.replace('.', '_')
        shutil.copyfile(repro / 'act-samples' / name, path)
        verify_info(modes, path, 'act', 8000, 1, 16)
        expected = reference(path)
        if len(expected) != 2 * frames:
            raise AssertionError(f'{name}: FFmpeg gives {len(expected)//2} frames')
        for how in ('file', 'pipe', 'redirect'):
            actual = decode(sox, path, root / 'real.raw', 'act', 16, how=how)
            if actual != expected:
                raise AssertionError(f'{name} ({how}): {len(actual)//2} frames; reference mismatch')
        result = run([sox, '--i', '-r', '-'], input=path.read_bytes())
        if result.stdout.strip() != b'8000':
            raise AssertionError(f'{name}: information query on a pipe failed')
        results.append({'kind': 'act', 'name': name, 'rate': 8000, 'channels': 1,
                        'bits': 16, 'frames': frames, 'ways': ['file', 'pipe', 'redirect'],
                        'pcm_sha256': hashlib.sha256(expected).hexdigest()})

    # One-field changes that FFmpeg still decodes must decode exactly.
    rec01 = (repro / 'act-samples' / 'REC01.act').read_bytes()
    for field, offset, value in [('byte-rate', 28, b'\x81'), ('block-align', 32, b'\x04'),
                                 ('channels', 22, b'\x02'), ('bits', 34, b'\x08'),
                                 ('format-tag', 20, b'\x02'), ('data-tag', 36, b'D'),
                                 ('riff-size-fits', 4, struct.pack('<I', 5112)),
                                 ('riff-size-zero', 4, bytes(4))]:
        path = root / f'REC01-{field}'
        blob = bytearray(rec01)
        blob[offset:offset + len(value)] = value
        path.write_bytes(blob)
        expected = reference(path)
        if decode(sox, path, root / 'variant.raw', 'act', 16) != expected or not expected:
            raise AssertionError(f'REC01 {field}: PCM differs from FFmpeg')
    results.append({'kind': 'act-header-variants', 'count': 8, 'status': 'PASS'})

    # FFmpeg must be able to seek in a redirected file: an MP4 whose index
    # follows ten minutes of audio cannot be read from a pipe.
    m4a = root / 'index-at-end.m4a'
    run(['ffmpeg', '-loglevel', 'error', '-nostdin', '-f', 'lavfi', '-i', 'sine=f=440:d=600',
         '-c:a', 'aac', '-b:a', '128k', m4a])
    blob = m4a.read_bytes()
    if not 0 < blob.find(b'mdat') < blob.find(b'moov'):
        raise AssertionError('index-at-end.m4a: index is not at the end')
    expected = reference(m4a)
    for how in ('file', 'redirect'):
        if decode(sox, m4a, root / 'm4a.raw', 'm4a', 16, how=how, filetype='m4a') != expected or not expected:
            raise AssertionError(f'MP4 with index at end ({how}): PCM differs from FFmpeg')
    results.append({'kind': 'mp4-index-at-end', 'ways': ['file', 'redirect'], 'status': 'PASS'})
    return results


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--sox', required=True, type=Path)
    parser.add_argument('--soxi', type=Path, help='optional actual soxi executable/alias')
    parser.add_argument('--libsox', type=Path, help='optional libsox_ng shared library')
    parser.add_argument('--repro', type=Path, help='optional original brief fixture directory')
    args = parser.parse_args()
    sox = args.sox.absolute()
    modes = [[sox, '--i']]
    if args.soxi:
        # Do not resolve the symlink: the basename selects soxi mode.
        modes.append([args.soxi.absolute()])
    libsox = args.libsox.absolute() if args.libsox and args.libsox.exists() else None
    with tempfile.TemporaryDirectory(prefix='sox-act-') as tmp:
        root = Path(tmp)
        results = verify_synthetic(sox, modes, root, libsox)
        if not libsox:
            results.append({'kind': 'library-stdin', 'status': 'SKIP (no --libsox)'})
        if args.repro:
            real = root / 'real'
            real.mkdir()
            results += verify_real(sox, modes, args.repro.resolve(strict=True), real)
    print(json.dumps({'status': 'PASS', 'cases': results}, indent=2, sort_keys=True))


if __name__ == '__main__':
    main()
