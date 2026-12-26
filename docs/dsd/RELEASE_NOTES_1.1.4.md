# SoX DSD 1.1.4 release notes

1.1.4 removes the click at the start and the end of DSD decodes, makes
the faster `lut` reconstruction tier automatic at DSD256, DSD512 and
DSD1024 too, fixes three defects at the edges of the `rate` effect, and
selects the AVX-512 kernel tier only on CPUs that also have AVX512VL. It
also fixes the problems that the first full test run on aarch64 (an Apple
M4) found. No filter, profile, passband, stopband, default rate, gain or
profile ID changes. Upstream base is still sox_ng 14.8.1.

The decoder edge work is a port of the fix built for the 2.0.0
development line (R7), adapted to the 1.1 line and its `lut` tier.

## DSD decodes no longer click at the start and the end

A DSD file is a cut from a longer noise-shaped bitstream, and the
reconstruction filters need samples beyond both ends. Since 1.1.0, when
DSD input started to route through the decoder, the decoder used numeric
zero there. The abrupt cut let the modulator's out-of-band noise into the
audio band: a click at the start and the end of many decodes. Even a file
of exact DSD idle pattern 0x4b decoded with a -36.7 dBFS click at each
end.

The decoder now continues the one-bit stream at each edge, per channel:

- An exact balanced idle pattern (eight repetitions of a byte with four
  ones) that covers the whole filter support is continued with its phase.
- Any other edge is continued by linear prediction from the nearest
  50 ms of the stream: a tapered autocorrelation, a double-double
  Levinson-Durbin recursion of order up to 2048, and checks that fall
  back to a coarser model, then to numeric zero (as for digital silence).
  The result depends only on the native bits, not on the FIR tier. It is
  the same with every compiler and CPU that evaluates binary64 without
  excess precision (x86-64, aarch64); an i386 build with x87 math
  predicts slightly different values.
- The decode profiles' final resampler receives extra intermediate
  samples before the first and after the last, decoded from the same
  continuation, and drops the outputs that belong to them.

Error against the true continuation (96 cuts of 0.25 s from 2 s streams
made by the 1.1.3 encoder, compared with the same samples of the full
decode; peak in the first and last millisecond, median / worst, dBFS;
legacy = `-D ... rate -u 48000`, int32):

| Stream | Path | First ms, 1.1.3 | First ms, 1.1.4 | Last ms, 1.1.3 | Last ms, 1.1.4 |
|---|---|---|---|---|---|
| silence, DSD64 | legacy | -74.7 / -65.9 | -148.8 / -140.7 | -76.6 / -64.7 | -149.3 / -137.4 |
| silence, DSD64 | mastering 48 kHz | -73.2 / -63.9 | -147.0 / -138.3 | -76.9 / -65.3 | -147.1 / -134.8 |
| silence, DSD128 | legacy | -84.7 / -71.6 | -186.6 / -180.6 | -88.5 / -69.6 | -186.6 / -186.6 |
| silence, DSD256 to DSD1024 | legacy | -150.1 to -110.4 / -99.8 to -72.4 | exact / at most 1 LSB | -146.1 to -111.2 / -108.5 to -90.5 | exact |
| signal, DSD64 | legacy | -39.2 / -30.2 | -68.0 / -55.2 | -63.5 / -52.5 | -92.7 / -82.3 |
| signal, DSD256 | mastering 48 kHz | -41.7 / -36.9 | -102.0 / -91.9 | -58.6 / -52.8 | -109.9 / -95.8 |

"Signal" is a 997 Hz sine at -26 dBFS plus pink noise; its remaining edge
error is the unpredictable part of the noise. The silence floor at DSD64
is about -140 dBFS, so the 1.1.4 edges are at that level.

Which outputs change, compared with 1.1.3:

- Legacy route: only samples within about 3.4 ms of either end (one LSB
  was seen at 3.33 ms); from 5 ms in, the output is identical. At DSD256
  to DSD1024 the `lut` tier, now automatic there (below), can also change
  rare samples by one LSB.
- Decode profiles at 32-bit output: samples within 5.7 ms of either end;
  elsewhere, rare samples differ by one LSB.
- Library binary64 output: every sample can change, by at most
  -192.8 dBFS beyond 5 ms from an edge and -251.7 dBFS beyond 10 ms (the
  extra frames shift the resampler's block alignment).

Cost: the decoder holds the first 50 ms of input before its first output,
and each edge takes a fixed amount of computation per file. On one core of
an AMD Ryzen Threadripper 7970X, a 30 s DSD64 decode to 48 kHz takes
0.14 s longer than in 1.1.3 (1.09 to 1.22 s, mastering), and 2 s files at
DSD64 and DSD128 take 0.06 to 0.14 s longer. At DSD256 to DSD1024, where
1.1.4 also selects the faster `lut` tier, 2 s files decode 0.27 to 1.71 s
faster than in 1.1.3 (DSD1024, mastering to 48 kHz: 2.86 to 1.42 s). On
an Apple M4 the figures are +0.16 s for the 30 s file, +0.10 to +0.21 s at
DSD64 and DSD128, and +0.003 to -0.87 s at DSD256 to DSD1024. The
predictor uses the AVX2 and AVX-512F kernel tiers where available and
Advanced SIMD (NEON) on aarch64, with results identical to its scalar
code.

FIR tiers: on the 32-bit outputs measured, the tiers agree as in 1.1.3
(`lut` can still differ from `scalar` by one LSB in rare samples). In
library binary64 output, tier differences near the edges grow from at
most -319.7 to at most -312.9 dBFS, because the filters now see predicted
values rather than plus or minus one there.

Decoder memory grows by the 50 ms history and the prediction work space:
a two-channel front end takes 1.4 to 2.7 MB instead of 12 to 43 KB, and
with the resampler's edge frames for 44.1 kHz output 2.6 MB at DSD64 up
to 22 MB at DSD1024. The `sox` command runs one front end per channel.
Peak memory of a stereo decode with the Nix `full` packages of 1.1.3 and
1.1.4 (2 s synthetic streams, 24-bit WAV output, `lut` automatic at every
rate in 1.1.4):

| Decode | DSD64 | DSD128 | DSD256 | DSD512 | DSD1024 |
|---|---:|---:|---:|---:|---:|
| mastering to 44.1 kHz | +3.6 MB | +7.3 MB | +11.4 MB | +19.5 MB | +30.6 MB |
| mastering to 48 kHz | +3.7 MB | +7.9 MB | +11.3 MB | +17.0 MB | +29.6 MB |
| default (no `-r`) | +2.0 MB | +3.8 MB | +4.2 MB | +5.1 MB | +5.1 MB |
| legacy, `-D ... rate -u 44100` | +2.6 MB | +5.2 MB | +5.7 MB | +6.2 MB | +7.2 MB |

1.1.3 peaks at 9.3 to 14.0 MB in these cases, 1.1.4 at 11.3 to 40.9 MB. A
30 s DSD64 file needs the same as a 2 s one (within about 0.5 MB).

## `lut` is the automatic tier at every DSD rate

1.1.3 selects the `lut` reconstruction tier automatically at DSD64 and
DSD128. 1.1.4 also selects it at DSD256, DSD512 and DSD1024. It evaluates the
same filters faster; rare samples can differ from the earlier tier by one
LSB. In 16 DSD256 recordings (91 minutes, decoded without dither) that was
about one 32-bit sample in 30 million and 2 of 3.87 billion 24-bit
samples. Synthetic streams, decoded the same way, cover all three clocks;
no DSD512 or DSD1024 recordings were available. `SOX_DSD_KERNEL_FIR` still
forces another tier. A 2 s mastering decode to 48 kHz takes 2.1× to 2.5×
less time on x86-64 and 1.5× to 1.8× less on an Apple M4; the legacy route
gains 2.2× to 2.8× and 1.7× to 2.0×. Evidence and timing:
`LUT_TIER_2026-12-04.md`, "DSD256 to DSD1024".

## `rate`: more accurate edges, three fixes

The public `rate` effect extends both ends of its input by linear
prediction before it filters. It now uses the same tapered double-double
predictor (order up to 512) in place of the unwindowed Vorbis LPC. Tonal
edges are about 60 dB more accurate (a -6 dBFS sine resampled from
44.1 to 48 kHz: first-ms error -101.8 to -163.7 dBFS, median of 96 cuts);
for noise neither predictor can do better than the unpredictable part.
Only samples near the ends change, and the number of samples does not:
changes larger than one LSB lie within about 6 ms of each end; one-LSB
(2^-31) changes reach about 34 ms in for 2:1 downsampling at default
quality and about 19 ms at the other ratios tested. The legacy `-D ... rate` route
uses this extension too.

Three defects, present in 1.1.3 and in sox_ng, are fixed:

- The last milliseconds of `rate` output depended on `--buffer`: with
  512, 1024 or 4096 the last 1.6 to 5.4 ms changed, by up to -25.7 dBFS
  on a 60 Hz sine.
- Input taken while the output buffer was full was counted as not
  consumed and offered again: 4410 frames at 88.2 kHz gave 4800 frames at
  48 kHz instead of 2400.
- Very short input could make `rate` loop forever at the end (16 of 84
  inputs of 1 to 4410 frames, and 99 to 101-byte DSD64 files on the
  legacy route); the process ignored SIGTERM.

## AVX-512 tier needs AVX512VL

The AVX-512 kernel object is compiled for AVX-512F only, but GCC emits 8
AVX512VL instructions in it (also in the 1.1.3 release build). The tier is
now selected only when the CPU also has AVX512VL. Every AVX-512 CPU except
Xeon Phi has it; on Xeon Phi, automatic selection uses AVX2 and a forced
`avx512` is refused.

## aarch64 and macOS

A full test run on an Apple M4 (macOS, clang) found the problems below.
All are in 1.1.3 too. The legacy encoder difference also occurs with
aarch64 Linux (GCC, run under qemu). On aarch64 the decoder's output
was already the same as on x86-64: in the `scalar` and `lut` tiers, edges
included, every word of the edge test receipts is identical.

- **Legacy encoder bitstream.** The legacy `sdm` encoder has one bitstream
  contract: the SSE2 recurrence and summation order of the 1.0.2 build.
  CPUs without SSE2 ran a scalar recurrence that sums in another order, so
  on aarch64 the trellis decisions, and the output bits, differed from
  x86-64 (`check-sdm-guard-policy` failed at its first case). The
  recurrence now uses the same two-lane operations on every CPU: SSE2
  instructions where SSE2 exists, the same operations in portable C
  elsewhere. Legacy encoder output on aarch64 changes to that of x86-64;
  x86-64 output does not change. As for the edge predictor, this holds
  where binary64 is evaluated without excess precision: an i386 build with
  x87 math still writes other bits.
  `check-sdm-guard-policy` still fails on aarch64 (Linux, under qemu) at
  a later case, `explicit-lowlevel-reference-5644800`, whose input passes
  through `rate -v`: from 44.1 kHz to 5.6448 MHz, `rate -v` differs from
  x86-64 in 2 of 22,579,200 samples by one 32-bit LSB, and the one-bit
  stream diverges from there. This is in 1.1.3 too and is not caused by
  FP contraction; its cause is not yet known. The Apple M4 fails the same
  case. The flake's `checked` package runs this test, so
  `nix build .#checked` fails on aarch64 (seen on the M4); `bare` builds
  there, and `full` and `bare` do not run the tests.
- **Static libsox and the test programs.** With `--disable-shared`, the
  libraries of the optional formats built into libsox were linked into
  `sox` only, so the DSD test programs could not be linked when such a
  format was built in: on macOS always (CoreAudio), on Linux with ALSA,
  FLAC and others. configure now passes these libraries to them.
- **`sox_init_encodinginfo`** now sets every field. It left `encoding`,
  `bits_per_sample` and `opposite_endian` unset, although the API accepts
  an uninitialized structure. An automatic variable could then carry a
  nonzero `opposite_endian`, which byte-swaps big-endian containers: on
  the M4 a DSD test program wrote DFF files with byte-swapped chunk IDs.
  The `sox` command was not affected.
- **`--report` and standard output.** The check that the JSON report and
  the audio do not both go to standard output compared the file identity
  of a path such as `/dev/stdout` with that of standard output, which
  fails on macOS when standard output is a pipe. `--report - ...
  /dev/stdout` was then refused only after the audio header had been
  written. `/dev/stdout` and `/dev/fd/N` (N being standard output) are now
  recognized by name.
- **The P10 qualification command** (`test/sox_p10_candidate`, not
  installed) needed the GNU linker's `--wrap`, which Apple's linker lacks.
  It now replaces the two entry points with a copy of the production code
  in which they are renamed, and links libsox statically where a static
  libsox is built. With a shared-only libsox it relies on symbol
  interposition (ELF); where the library binds its own definition
  (macOS), it refuses to run instead of testing the production code.

## Tests

- New: `make check-dsd-edges` runs the predictor's scalar/vector identity
  test (AVX2 and AVX-512F on x86-64, Advanced SIMD on aarch64) and the
  idle-edge contract tests.
- `check-dsd-lut` compares `lut` with `scalar` through the public decoder
  and the command line at all five DSD clocks (1.1.3: DSD64 and DSD128),
  and checks that automatic selection gives `lut` at each of them.
- Changed with the intended edge changes, each shown to differ only at
  edge samples:
  - the finite-convolution oracles that extend the input with zeros
    (`check-dsd-qualification-112` full path, `check-dsd` P06 scalar and
    P17 numeric) now compare outputs whose window lies inside the stream
    and bound the edge outputs; the P06 oracle also evaluates the exact
    edge operator over the input extended by the decoder's continuation;
  - the `check-dsd` P07 composite reference is now built from the true
    continuation of its periodic input, with an endpoint tolerance of
    1e-5 in place of 0.0085;
  - the nine pinned public `rate` outputs of `check-dsd` P07 and four
    pinned `rate` + one-bit dither encodes in `check-sdm-guard-policy`
    are re-baselined.
- The `check-dsd` P08 fixture that repeated 0x69, an idle cycle that now
  decodes to exact silence, is a random stream.
- Memory and allocation-count bounds in the decoder tests; the P16 and P17
  ISA matrices get longer timeouts (each of their short decodes pays the
  fixed edge cost).
