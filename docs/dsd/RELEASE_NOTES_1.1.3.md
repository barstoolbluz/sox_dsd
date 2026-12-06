# SoX DSD 1.1.3 release notes

1.1.3 adds a faster reconstruction tier for DSD64 and DSD128 input, and
fixes how SoX tells ACT recordings from WAV files and how it gives stdin
and other unseekable input to FFmpeg. No filter, profile, passband,
stopband, default rate, gain or profile ID changes. Upstream base is still
sox_ng 14.8.1.

## Faster DSD64 and DSD128 decoding: the `lut` tier

`lut` is a new reconstruction FIR tier. Automatic selection uses it for
DSD64 and DSD128 input; DSD256, DSD512 and DSD1024 keep their earlier
automatic tier until they receive their own qualification.
`SOX_DSD_KERNEL_FIR=lut` forces it at any clock. It evaluates the same
filters: the first three half-band stages as one exact composite filter,
read from packed bits through lookup tables, and the remaining stages
through the existing block kernels. Builds with excess intermediate
precision never select it automatically. Decoder reports give
`fir_kernel_actual` as `lut` and add `bank_lut_composite_sha256`.

The tier is not bit-identical to `scalar`, because the summation order in
the folded stages differs; it meets the section 8.6 contract of
[DSD design](DSD_DESIGN.md). **Default DSD64 and DSD128 decodes can
therefore differ from 1.1.2 by one LSB in rare samples at 32-bit output:**
8 of 253,228,080 samples in four commercial tracks. The 24-bit and 16-bit
outputs measured were byte-identical to 1.1.2.

Decoding 60 seconds of audio was 2.76 to 2.85 times faster than 1.1.2 in
CPU time on a prepared AMD Ryzen Threadripper 7970X, and 2.33 to 2.39
times faster on an Apple M4. Method, spreads, memory bounds and the equivalence suite are in
[the lut tier note](LUT_TIER_2026-12-04.md). `make check-dsd-lut` runs
the equivalence suite and checks the generated tables.

## ACT recordings and WAV files

This affects builds with FFmpeg.

An ACT recording (G.729 speech from a voice recorder) starts with a
512-byte fake 8 kHz PCM WAV header. Autodetection took any RIFF file with
the byte 0x84 at offset 256 as ACT, ahead of WAV. In a WAV file that byte
is often audio data, so valid WAV files were decoded by FFmpeg as G.729
noise, or a 32-bit WAV as 16-bit, with exit status 0.

Autodetection now matches what FFmpeg's ACT demuxer matches: "RIFF",
"WAVE", a 16-byte fmt chunk, zeros from offset 44 to 255 and 0x84 at 256.
A WAV file that starts with silence can still have all of these bytes, so
the data chunk size decides:

- When the length of the input is known (a file by name, stdin
  redirected from a file, or a memory buffer): ACT if the input is at
  least 512 bytes and its data chunk does not fit in it, because ACT
  gives the uncompressed size, 8 bytes per millisecond, and the file
  holds about 1. Otherwise WAV.
- When it is not known (a pipe, a FIFO or a URL): an input shorter than
  512 bytes is WAV, as it is to FFmpeg. ACT if the data size is nonzero
  and equals 8 bytes per millisecond of the duration that ACT stores at
  offsets 257 to 263, as in the recorders' files. Otherwise SoX refuses
  the input rather than guess:

  ```
  can't tell whether input `-' is ACT or WAV; give its type with -t act or -t wav
  ```

Limits of the rule:

- An ACT recording shorter than about 130 ms, read by name, has a data
  chunk that fits and is read as WAV.
- A WAV file that starts with silence, has 0x84 at offset 256 and has a
  data size larger than the file (a truncated file, or one written to a
  pipe with a placeholder size) is read as ACT by name. FFmpeg's own probe
  agrees.
- `soxi` and `sox --i` cannot be given a type, so they cannot read an
  input that is refused as ambiguous.

## FFmpeg input from stdin, pipes and FIFOs

- **Information queries.** `soxi` and `sox --i` failed on every input read
  through FFmpeg, with "closing output or input stream failed: Illegal
  seek". They now ask FFmpeg for one audio frame and check its exit status
  before they show anything.
- **stdin redirected from a file.** FFmpeg started reading where stdio's
  read-ahead had left the descriptor, and an ACT recording failed with
  "premature EOF", even with `-t act`. SoX now moves the descriptor to the
  position it has reached and lets FFmpeg read the file itself, so FFmpeg
  can also seek in it.
- **stdin from a pipe, a named FIFO and `/dev/stdin`.** A child process
  copies to FFmpeg the bytes that autodetection has read, then the rest of
  the input. Before, nothing collected that process: after an information
  query it stayed alive as long as the writer kept stdin open. The parent
  also replaced its own descriptor 0. A named FIFO or `/dev/stdin` with an
  FFmpeg format was opened again by FFmpeg, which missed the bytes SoX had
  read, or waited for a writer that had gone. Now the process is collected
  when the input closes, a failure to copy the input fails the conversion
  ("copying standard input to the decoder failed"), and descriptor 0 is
  left as it is. Where the C library does not tell how much stdio has read
  ahead (glibc, macOS and musl do), the copy waits for full blocks.
- **Library use.** `sox_close()` and a failed open release the
  reservation of stdin, so the next open of `-` works.
- Platforms without `fork()`, such as Windows, keep the earlier stdin
  handling.

## Input replay buffer

Autodetection keeps the bytes it reads from an unseekable input in a
replay buffer. A WAV file read from a pipe whose first chunk is longer
than the autodetection probe, such as a JUNK chunk before "fmt ", aborted
with a double free. The buffer is now released in one place, and related
faults in `lsx_unreadbuf()`, `lsx_readbuf_rewind()` and `lsx_seeki()` are
fixed. Upstream sox_ng 3309669dd still has the double free.

## Known limits

- FFmpeg cannot read an MP4 or M4A file with its index at the end from a
  pipe. It then exits with status 0 and partial or no audio, which SoX
  cannot detect. Give such a file by name or as redirected stdin.
- When a conversion from stdin stops early (for example with `trim`) and
  the writer keeps stdin open without writing, SoX waits for the rest of
  the input and fails after 30 seconds without progress. This is not new.
- A library caller that closes an FFmpeg input before its end gets a
  failure from `sox_close()`, because FFmpeg is stopped by the closed
  pipe. This is not new.
- ACT from a memory buffer is not supported.
- The FFmpeg and stdin changes were tested on Linux only.

## Reproduce and review

```sh
make check
make check-sync             # includes check-sync-act
make check-dsd-lut
make check-dsd-optimization
make check-dsd-cli
make check-dsd DSD_PHASE=P18
```

`check-sync-act` (`tests/sync/test_act_ffmpeg.py`) needs no network and no
installed FFmpeg: a stand-in for FFmpeg reads stdin and records what it
receives. With `--libsox src/.libs/libsox_ng.so` it adds library checks
through ctypes. With `--repro DIR` and the real FFmpeg on `PATH` it also
compares decodes of real ACT recordings with FFmpeg's own PCM, and decodes
an MP4 with its index at the end from redirected stdin. DIR holds
`s16-44k1-stereo.wav` and `s32-88k2-stereo.wav`, two one-second stereo WAV
files that the old rule took as ACT, and, under `act-samples/`, six
recordings from <https://samples.ffmpeg.org/A-codecs/act/> (that archive's
`REC01.ACT` and `REC02.ACT` renamed `REC01-2006.ACT` and `REC02-2006.ACT`).
They are not in the repository.
