# Using SoX DSD

SoX DSD converts PCM, native DSD, and DSD-over-PCM files with the familiar
`sox [options] input [output-options] output [effects]` command line. The
input and output formats decide whether to decode, encode, or simply repack
DSD. You normally do not need DSD-specific flags.

This guide describes the Phase 08 binary64 line as amended on November 21,
2026.  The historical SoX DSD 1.1.x release line is distinct; its SDM-8
encoder policy is not adopted here. For all SoX options and effects, consult
`man sox`, `man soxeffect_ng`, and `man soxformat_ng`. `sox --help-dsd` displays
short examples.

## Basic conversions

```sh
# DSD to an ordinary WAV. Unified mastering reconstruction is automatic.
sox music.dsf music.wav

# Specify a PCM output rate and bit depth. File-specific flags precede output.
sox music.dsf -r 96k -b 24 music-96k.wav

# A different PCM container, if supported by this build.
sox music.dff -b 24 music.flac

# PCM to DSD128; bit clock and qualified encoder are chosen automatically.
sox music.wav -r dsd128 music.dsf

# PCM to DSD64: omitting -r selects DSD64 for PCM-origin native DSD output.
sox music.wav music.dsf

# Change DSD container without decoding or encoding.
sox music.dsf music.dff
sox music.dff music-copy.dsf
```

The format suffix identifies WAV, DSF, or DSDIFF (`.dff`). For filenames
without recognizable suffixes, use SoX's normal `-t` format option. WSD is
read-only. DST-compressed DSDIFF is not supported.

### Sample rate and precision

`-r 96k` specifies 96,000 PCM frames per second. `-r dsd128` specifies
5,644,800 **one-bit DSD frames per second**, and is valid only for DSF/DSDIFF
output. Both forms retain the normal SoX placement rule: `-r` before the
output filename changes **output** format. Existing numeric rates such as
`-r 5644800` remain valid. Named rates are `dsd64`, `dsd128`, `dsd256`,
`dsd512`, `dsd1024` (case-insensitive).

Without `-r`, mastering DSD64 decoding produces 88.2 kHz PCM, DSD128
produces 176.4 kHz, DSD256 and DSD512 produce 352.8 kHz, and DSD1024
produces 705.6 kHz PCM. WAV output defaults to signed 24-bit PCM.
Other PCM containers use their closest supported conventional lossless depth.
Specify `-b 24` when a particular output format allows it and you require it.
Supported explicit reconstruction PCM rates are 44.1, 48, 88.2, 96, 176.4,
192, 352.8, 384, 705.6 and 1411.2 kHz; the selected profile and container
must also support the request.

## Loud PCM masters: clipping and headroom

PCM samples below 0 dBFS can overshoot **between** samples after
reconstruction/interpolation. At **DSD64 and DSD128**, the certified
switched-resonator modulators use **unity default gain**; the old 0.9 cut and
0.45 modulator-protection ceiling have been removed. The fast one-pass default
still warns and clips *actual interpolated excursions above nominal native
full scale* (0.5 with ordinary 0.5 reference scaling), not samples in
(0.45, 0.5]. The resonator itself enforces the separate certified envelope
0.5 + 2^-28. A strict conversion fails on values outside that envelope.

The owner-qualified R5 DSD256 and R15 DSD512 defaults use unity gain and a 0.5 ceiling;
they admit no strict-mode peak above 0.5. Explicit v2 DSD512, legacy-precision DSD1024 and the exact-ID
DSD256 v1 replay profile retain the older 0.9 gain and 0.45 protective ceiling. At every rate, clipping warnings report
actual alterations; state and numerical guards remain active.

```sh
# Normal, fast, one-pass conversion; report if interpolation clips.
sox loud.wav -r dsd128 loud.dsf

# Fixed 2 dB cut before modulation. No scan, no automatic normalization.
sox --headroom 2 loud.wav -r dsd128 reduced.dsf

# Measure the full interpolated peak; cut only when it exceeds full scale.
sox --auto-headroom loud.wav -r dsd128 measured.dsf

# Alternatively, reject an input outside the certified/legacy bound.
sox --dsd-clip error loud.wav -r dsd128 strict.dsf

# Require strict behavior after measured headroom, and keep the measurements.
sox --dsd-clip error --auto-headroom --report encode.json \
  loud.wav -r dsd128 measured.dsf
```

`--headroom` accepts a **nonnegative attenuation** in dB (`0` through `120`),
not a signed gain: `--headroom 2` requests exactly a 2 dB cut. `--headroom 0`
is equivalent to the default of the unity-gain encoders (DSD64/128, the DSD256 R5
default, R15 DSD512 default and binary64 DSD1024 SDM-8) for input that remains within the nominal 0.5
ceiling; on explicit v2 DSD512, legacy-precision DSD1024 and DSD256 v1 replay it overrides the
historical 0.91515 dB implicit cut. Inter-sample overshoots may still exceed nominal full scale,
regardless of source sample peaks.

`--auto-headroom` measures the actual source-rate conversion, prefilter,
final interpolation and finite tail. It applies **one shared attenuation
across all channels**, without boosting quiet audio, and only if needed.
Its target is **0.5 at the DSD64/128/256/512 defaults and binary64 DSD1024** and **0.45 at
explicit v2 DSD512, legacy-precision DSD1024 or DSD256 v1 replay** (native
modulator input units). The certified rate's target is nominal full scale, not
a lower stability margin. The plain and measured defaults are bit-identical
for a signal whose interpolated peak is within the relevant target. The two
headroom choices cannot be combined. Both work with an explicit `pcmdsd`
effect, and both leave native DSD bit-preserving repacks and PCM-only
operations unchanged (the flags are rejected without a composite encoder).

Automatic measurement uses a PCM-rate temporary file to handle long
programmes and non-seekable inputs without storing them in memory. It runs
the interpolation twice, uses more disk space/I/O, and takes longer than
one-pass encoding. It does **not** silently substitute a different SDM
profile. The `--plan` policy names the selected mode and
`encoder.warning_clip_ceiling` and `encoder.planned_linear_gain` (null for
the not-yet-measured automatic mode), while `--report` records
`clip_ceiling_applied`, `headroom_applied_db` (including the implicit cut), and
`clipped_interpolated_samples` for each executed encoder channel, as well as an
`encoder_interpolation` clipping aggregate and a report warning when clipping
occurs. A strict-mode failure removes a partial regular output file. The other
numeric and state bounds still apply in every mode.

## Native DSD versus processing

A direct DSF-to-DSDIFF conversion (or the reverse) at the same bit clock,
with no PCM-domain operations, **repackages the native bitstream**. It does
not run a reconstruction FIR or noise-shaping encoder. A different output
DSD bit clock, gain, resampling, or ordinary audio effects require a PCM
processing stage and usually a re-encode for native DSD output.

```sh
# Native repacking, without altering the DSD pulses.
sox concert.dsf concert.dff

# DSD64 to DSD128 is NOT a native repack: it requires decode/re-encode.
sox concert.dsf -r dsd128 concert-upconverted.dsf

# Apply an audio effect in reconstructed PCM, then write a WAV.
sox concert.dsf filtered.wav highpass 20
```

Native channel identity is preserved where the output format can represent
it. The command rejects a change that would silently discard a known
identity unless you explicitly select `--dsd-layout-loss warn` and the
writer supports the resulting layout. The optional `--dsd-layout` assigns
speaker roles when input metadata does not provide them.

## DoP transport

DoP packages each group of 16 chronological native DSD bits into a 24-bit
PCM word with an alternating marker. It **does not** reconstruct musical PCM.
Its apparent PCM rate is the source DSD rate / 16. DoP audio requires a
receiver that understands this transport.

```sh
sox --dop concert.dsf transport.wav
sox --plan --dop concert.dsf transport.wav

# The equivalent low-level SoX effect remains available.
sox concert.dsf transport.wav dop
```

| Source | DoP PCM carrier rate |
| --- | ---: |
| DSD64 | 176,400 Hz |
| DSD128 | 352,800 Hz |
| DSD256 | 705,600 Hz |
| DSD512 | 1,411,200 Hz |
| DSD1024 | 2,822,400 Hz |

`--dop` uses the existing terminal `dop` effect, not an independent
conversion engine. The output must support lossless signed 24-bit PCM. Do
not add PCM resampling, ordinary audio effects, or a second `dop` effect
when packaging unmodified native bits. Wrong carrier rates and output
precision are errors, not automatic substitutions. File support does not
guarantee that a particular DAC or media player can accept the stream.

### PCM output destinations

Subject to the codecs compiled into SoX, default-precision decoding can
write WAV, AIFF, AU, W64, CAF, FLAC, WavPack, MP3, MP2, Ogg Vorbis and Opus.
With `--precision 64` the same conversion writes WAV (RF64 above 4 GiB), W64,
CAF, AIFF, AU, raw, FLAC, WavPack and the other integer, floating-point and
companded PCM files, each sample rounded once to the format of the file.
These effects run on binary64 samples: `trim`, `pad`, `fade`, `vol`, a fixed
`gain`, `remix`, `channels`, `rate`, the biquad filters (`highpass`,
`lowpass`, `equalizer`, `bass`, `treble`, `bandpass`, `bandreject`, `allpass`,
`band`, `deemph`, `riaa`, `biquad`) and `dither`, which SoX also adds on its
own below 24 bits unless `-D` is given. Nothing is clipped between them; the
output file clips once and SoX reports it. Lossy codecs, other effects,
`gain -n`/`-l`, `-G` and `--norm` are refused before any write. `dop` takes
the bits of the binary64 encoder. Standard precision stays the default.

```sh
sox source.dsf decoded.flac
sox source.dsf -b 16 -r 44100 decoded.flac
sox source.dsf -r 44100 decoded.mp3
```

FLAC and WavPack default to 24-bit PCM; use `-b` to request a supported
precision. `-b 32` writes 32-bit FLAC; this needs libFLAC 1.4.0 or later, and
a build with an older one refuses before any write. `-e floating-point`
writes 32-bit float WavPack. Lossy codecs do not accept an explicit sample precision.
For destinations with a discrete rate list, an implicit unsupported rate
is replaced by a supported rate with a warning; an unsupported explicit
`-r` fails. MP3 and MP2 accept 44.1 or 48 kHz for DSD decode; Opus accepts
48 kHz. A terminal rate effect may also be adjusted with a warning.
FLAC accepts at most eight channels and 1,048,575 Hz; Vorbis at most
255 channels and 200 kHz; MP3/MP2 at most two channels; Opus at most eight.
The CLI checks these limits before opening the destination.

Mono and stereo have conventional order for every destination. FLAC uses
its defined channel orders (side channels for 5.0/5.1); WavPack carries
the supported mask order (back channels for DSF 5.1). Other known layouts
that a writer cannot represent fail unless `--dsd-layout-loss warn`
authorizes metadata loss. This does not permute samples. For example,
Vorbis and Opus use FL, FC, FR, BL, BR, LFE for 5.1; writing a different
source order with the warning can assign samples to unintended speakers.
See [layout contract](LAYOUT_CONTRACT.md).

On POSIX, a failed legacy codec open removes a newly created empty regular
file only after verifying its identity; existing paths and links are not
unlinked. This does not promise atomic replacement or full codec resource
admission (see OI-W10-01 and OI-W10-09).

On Linux, a DSD conversion that replaces an existing regular file writes a
new file in the same directory, flushes it to the disk and renames it over
the old one at the end. If the job fails or is stopped (Ctrl-C, or any other
signal), the old file stays as it was. If another program replaces the old
file during the job, SoX leaves that file alone and the job fails. On a
filesystem without `O_TMPFILE` a killed job (SIGKILL) can leave a `.sox-*`
file, which you can delete. Both files need disk space until the end, and other hard links to the old
file keep the old content. If SoX cannot do this (for example, no write
permission in the directory), it writes into the old file directly.

## See what will happen without converting

```sh
sox --plan concert.dsf planned.wav
sox --plan concert.wav -r dsd512 planned.dsf
sox --plan --dop concert.dsf transport.wav
```

The command prints JSON showing the input/output domains, sample rates,
steps, qualified identities, and `executable` result. It reads input
metadata but never opens an audio output. `--plan` is a preflight, not a
promise that source decoding or modulation cannot fail at runtime.

## Record what actually happened

```sh
sox --report decode.json concert.dsf concert.wav
sox --report encode.json concert.wav -r dsd128 concert.dsf

# Put a plan into a named JSON file rather than stdout.
sox --plan --report planned.json concert.dsf planned.wav
```

`--report` writes a final JSON record after closing audio, with native-bit
statistics, profile and kernel identities, clipping/stability diagnostics,
and conversion status as available. It does not request different audio
processing. Report paths cannot alias the input or audio output. `--report -`
writes JSON to stdout only if audio does not use stdout. Reports are for
DSD conversions; PCM-only commands continue to use normal SoX diagnostics.

## Qualified profiles for advanced use

The normal profile is **mastering**; you do not need to specify it. For DSD
reconstruction, `--decode mastering` and omitting `--decode` use the same
unified mastering selection (former v1 FIRs at DSD64/128, 1.1.2 FIRs at
DSD256/512/1024). `--decode wideband` is the only
alternative. Canonical decoder IDs are unversioned and pin the native
input clock. The v2 decoder, `conservative`, `legacy` decoder, and old
versioned decoder IDs were retired on this line:

```sh
# Unified mastering, DSD64 input.
sox --decode decode.mastering.dsd64 source64.dsf mastering.wav

# Unified mastering, DSD128 input.
sox --decode decode.mastering.dsd128 source128.dsf mastering.wav

# Wideband reconstruction with explicit bandwidth policy.
sox --decode wideband --dsd-bandwidth strict source64.dsf \
  -r 176400 wide.wav

# The encoder is still versioned: certified v3, DSD128 output.
sox --encode encode.mastering.v3.dsd128 source.wav -r dsd128 output.dsf
```

For encoding, `--encode default` and `--encode mastering` select the certified mastering-v3
switched-resonator modulator for DSD64/128, mastering-v4 R5 for DSD256 and
mastering-v3 R15 for DSD512 (both precisions) and mastering-v2 CLANS-7 for DSD1024 in legacy precision.
With `--precision 64`, DSD1024 selects the development SDM-8 `sdm1024` instead. The DSD256 R5 profile is qualified
by owner decision at both precisions. `--encode encode.mastering.v1.dsd256`
retains the old profile for exact-ID replay at default precision only
(`qualified: false`); it retains the old gain, guards and warning. The
DSD256 v1 replay, explicit v2 DSD512 and legacy DSD1024 encoders
remain usable, but stability with the 1.1.2 front end has **not yet been
retested**. P15/P21 stability results apply only to their former front end.
The v1 IDs at DSD64/128 are not selected on this binary64 line; 2.0.0 has
not been released. A mismatched version-pinned native bit clock causes an error.
Unsupported or unqualified legacy composite profiles do not acquire
qualification through these selectors. Only interpolated samples above the warning ceiling are clipped;
nonfinite samples and modulator-state guard failures still stop the
conversion. The warning ceiling is 0.5 for the DSD64/128/256/512 defaults, equal to
the nominal strict-input threshold; the explicit v2 DSD512, legacy-precision DSD1024 and DSD256 v1 warning ceiling
is 0.45, below that threshold. Use
`--dsd-clip error` to turn input-level overshoots into fatal errors, or
`--headroom` / `--auto-headroom` to avoid clipping without modifying the
mastering profile. See [Loud PCM masters](#loud-pcm-masters-clipping-and-headroom).

### DSD512 R15

The default `encode.mastering.v3.dsd512` uses unity SACD gain and exact 0.5 admission at both precisions. Explicit `encode.mastering.v2.dsd512` remains development-selectable at default precision only (0.9 gain, 0.45 warning ceiling). See [controller and tier details](SDM512_R15_INTEGRATION.md).

### DSD1024 SDM-8 (binary64)

```sh
sox --precision 64 source.wav -r dsd1024 output.dsf
sox --precision 64 --encode sdm1024 source.wav -r dsd1024 output.dff
```

Both commands select the same eight-state tree-sum controller, frozen ID
`a2d3a44c9d11d956`. The exact profile ID is `encode.sdm1024.v1.dsd1024`.
This development candidate is pending production qualification. It uses
unity SACD gain and rejects interpolated native amplitudes above 0.5,
including in warn mode; it never silently clips or recovers a failed state.
Explicit fixed or measured headroom remains available. Auto and 32-bit PCM
precision retain the incumbent DSD1024 profile. DSD512 uses R15 at both precisions.
See [qualification](SDM1024_INTEGRATION.md).

### Explicit SDM-10 DSD64 encoder

`--encode sdm7` (exact ID `encode.sdm7.v1.dsd64`) selects the R13-FP-01
SDM-7 at DSD64 only, pending release qualification. Both precision routes
retain unity SACD gain and the ±0.5 warn-and-clip ceiling. The default is
unchanged. `--sdm7-workers 0..3` requests extra workers per channel (default 3);
AVX-512 uses workers where physical cores permit;
AVX2, AVX and portable run serially. Reports name the tier and actual worker counts. See [SDM-7 integration](SDM7_R13_INTEGRATION.md).

`--encode sdm10` (exact ID `encode.sdm10.v1.dsd64`) selects owner-qualified
R9 candidate `1b9154348dda` at DSD64 only, with or without `--precision 64`.
It does not change the default. Unity SACD gain maps PCM full scale to
native 0.5; warn mode clips overs above ±0.5. Strict mode rejects overloads.

```sh
sox --encode sdm10 source.wav -r dsd64 output.dsf
sox --precision 64 --encode sdm10 --report encode.json source.wav -r dsd64 output.dsf
```

Sustained near-full-scale DC may be unstable. In the owner’s signed-DC soak,
the −0.4995 native DC case first failed in second 419 (821,729 interventions
in that second). The owner accepts this limitation and waives the 1800 s
soak on the basis of native qualification and the 240-entry music corpus.
Guard interventions retain guarded decisions, warn once per affected channel,
and are counted as `sdm10_guard_interventions` in each encoder report row.
See [integration and qualification](SDM10_R9_INTEGRATION.md).

### Explicit SDM-12 DSD64 encoder

`--encode sdm8` selects the current v3 switched-resonator profile at DSD64
or DSD128. `--encode sdm12` (exact ID `encode.sdm12.v1.dsd64`) selects the
R16 predictive SDM-12 at DSD64 only. No selector changes the existing defaults.
`sdm8` at other rates and `sdm12` at any other rate fail. The low-level
`sdm -f sdm-8` and `dither -p 1` remain separate legacy paths; `--encode legacy`
and `--encode experimental` are not supported.

```sh
sox --encode sdm12 source.wav -r dsd64 output.dsf
sox --multi-threaded --encode sdm12 --sdm12-workers 3 --report encode.json \
  source.wav -r dsd64 output.dff
```

The development profile uses unity SACD gain: 0 dBFS PCM maps to 0.5 native
units and the interpolation clip ceiling is ±0.5. `--headroom 0` is unity;
positive `--headroom` attenuates, and `--auto-headroom` measures against 0.5
without boosting. Strict clipping and state/search errors fail the job.
The default DSD64/128/256 profiles also use unity gain and a 0.5 ceiling;
explicit v2 DSD512, legacy-precision DSD1024 and DSD256 v1 replay retain 0.9 gain and a 0.45 ceiling in warn mode.
Both precision modes support SDM-12. Native binary64 encoding is available
at DSD64/128/256/512/1024 (R5 only at DSD256, R15 v3 at DSD512, SDM-8 only at DSD1024);
binary64 decoding and transcoding are available at every rate with a reconstruction
front end, DSD64 to DSD1024 (owner directive, 2026-12-24).
`pcmdsd --reference auto|pcm|dsd` sets the native amplitude per PCM unit:
`auto` uses the planned reference (0.5 for PCM-origin input), `pcm` forces
0.5, and `dsd` forces 1.0. SDM-12 retains its ±0.5 envelope in all cases.

`--sdm12-workers 0|1|2|3` requests speculative workers **per channel**, in
addition to its encoder thread. The default is three. Three workers require
four eligible physical cores in total with serial channel flows; concurrent
flows need four per channel (eight for stereo, 24 for six channels).
With insufficient permitted cores or without a supported backend, fewer or
zero workers may run. One warning per affected channel gives requested and
minimum effective workers over calls committing at least 4096 samples, with
the cause when known. Short final calls are excluded and encoding continues.
The report records actual backend and effective worker range for eligible calls. `--multi-threaded` enables concurrent channel flows
where supported by the legacy SoX effects chain. The decoders of DSD inputs
use all threads, also for one channel, at both precisions. At standard
precision a command with several effects chains (`:`) and a DSD-to-DSD
conversion without effects use one thread per channel instead, and Ogg
Vorbis output from a single source uses one thread. With
`--precision 64` it runs the front end and the modulator of every encoder
channel, and every decoder channel, in their own threads, up to
`OMP_NUM_THREADS` and the permitted CPUs. Speculative SDM-7 and SDM-12
workers then use a separate physical-core group per channel. Without it the
native binary64 coordinator calls channels serially and reuses the same
physical-core group. The output does not depend on the number of threads.
`-V3` prints the number in use, for example `native DSD encode: 5 thread(s)`;
it is 1 when a small memory budget leaves no room for workers.
Worker settings do not change the bits.
The frozen R16 profile improves audio-band residual at the cost of increased
ultrasonic residual in some bands. See [integration and qualification](SDM12_R16_INTEGRATION.md).

The low-level `rate -v` effect changes the resampling response and can
therefore change one-bit output relative to an unqualified legacy `rate`
followed by `dither -p 1`. It is not the default qualified encoder path.

Additional controls: `--dsd-bandwidth adapt|strict` (default `adapt`, which
allows a reduced passband when decoding to a lower PCM rate),
`--dsd-level preserve|sacd` (default `preserve`, with `sacd` multiplying the
reconstructed amplitude by two), `--dsd-clip warn|error` (default `warn`),
`--headroom DB`, `--auto-headroom`, `--dsd-layout`,
`--dsd-layout-loss`, and `--dsd-mode native` (rejects any
route that would require PCM processing). For compatibility,
`--dsd-mode legacy` still accepts PCM-only SoX operations, but **never**
bypasses qualified routing for a DSD input or output. DSD rate changes,
DSD-to-PCM decoding and PCM-to-DSD encoding use the same planned graph
as automatic mode, whether or not `--plan` or `--report` is present.
To select unqualified low-level modulation explicitly, use the `sdm`
effect; do not rely on implicit legacy container conversion.

With an explicit `dsdpcm` effect, the global `--decode` and `--dsd-level`
settings also control the decoder and reconstruction gain. Effect-local `-p`
and `-l` settings remain available; incompatible global and local selections
are rejected before conversion.

The `SOX_DSD_KERNEL_FIR` and `SOX_DSD_KERNEL_SDM` environment variables
select supported execution tiers for reproducible numerical checks. The traditional `sdm`, `dsdpcm`,
`pcmdsd`, and `dop` effects remain accessible in the normal SoX grammar.

## Common mistakes and how to fix them

| Error | What to do |
| --- | --- |
| `-r dsd128` used with a WAV output | Use `-r 96k` for PCM, or write `.dsf`/`.dff` for DSD128. |
| Named DSD rate placed before the input filename | Place `-r dsd128` between input and output. |
| Pinned decoder native clock differs from the source | Select the matching `decode.*.dsdNNN` ID or omit `--decode`. |
| Pinned encoder native clock differs from the destination | Select the matching encoder ID or omit `--encode`. |
| DoP rejected for 16-bit / lossy output | Use a 24-bit-capable lossless destination, such as `.wav`. |
| DoP fails with PCM processing effects | Convert to ordinary PCM instead, or remove the effects for native DoP. |
| Strict bandwidth refuses the requested PCM rate | Increase the output PCM rate, or use the default `adapt` policy. |
| Native repacking refuses channel roles | Inspect the source and destination layout; use advanced role policy only when metadata loss is acceptable. |

## Older 1.0.4 DSD-specific command spellings

The new interface replaces `--dsd-decode`, `--dsd-encode`, `--dsd-plan`,
and `--dsd-report` with `--decode`, `--encode`, `--plan`, and `--report`.
It changes the DSD-routing default from legacy to automatic. On the
Phase 08 binary64 line, `--decode mastering` and the automatic default both
select the unified mastering decoder (1.1.2 FIRs at DSD256+). Use `--decode wideband` for the
alternative. Versioned decoder IDs and `conservative` are retired.
These changes affect SoX DSD-specific 1.0.4 controls, not conventional
SoX/SoX-NG syntax. See [the migration table](MIGRATION_P15.md).
