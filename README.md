# SoX DSD

SoX DSD is a fork of [SoX-NG](https://codeberg.org/sox_ng/sox_ng),
with better DSD support as its first priority. It remains a general-purpose
SoX: the existing formats, effects, command-line tools and build system
are part of the project, not something we plan to replace.

SoX-NG maintains and improves SoX by bringing together fixes and new work
from distributions and other forks. SoX DSD builds on that work, but is
putting more effort into DSD and into the numerical quality of audio
processing more generally.

## What is different?

### DSD

The current work extends DSD64, DSD128 and DSD256 processing, including
native DSF and DSDIFF I/O, DSD-to-PCM reconstruction, and DSD encoding.
It adds DSD-aware planning and versioned reconstruction filters rather
than treating all DSD-to-PCM conversions as interchangeable.

**DSD512 and DSD1024 file and transport paths are enabled as of P21
(2026-10-23).** DSF and DSDIFF support native read/write, WSD supports
native read, and DoP transport is enabled for both clocks. The DSD512
mastering default is the owner-qualified R15 controller at both PCM precisions.
The explicit v2 DSD512 profile and legacy-precision DSD1024 encoder use v2 CLANS-7.
Their prior stability results were obtained with the old front end;
stability with the 1.1.2 FIR front end has not yet been retested. The DSD256
v1 replay profile has the same retest status. Binary64 DSD1024 uses the
development SDM1024 (SDM-8) encoder; its `--plan` entry also reports that its
stability with the 1.1.2 front end is not yet retested. The DSD256 default is
the owner-qualified v4 R5 encoder. The v1 DSD512/1024 encoders remain unqualified. File
and DoP authorization does not establish support
on any particular player, DAC or transport device. See
[the P21 authorization record](docs/dsd/amendments/P21_HIGH_RATE_ENABLEMENT_2026-10-23.md).

The default DSD-to-PCM decoder is the unified **mastering** profile;
**wideband** is the only alternative. DSD64/128 retain the former v1
mastering filters. At DSD256/512/1024, mastering uses the 1.1.2 FIR banks
and clocks (352.8/352.8/705.6 kHz intermediate rates). Decoder IDs are
unversioned, for example:

    sox --decode decode.mastering.dsd64 \
      input.dsf -r 176400 -b 24 output.wav

The *encoder* IDs remain versioned: v3 at DSD64/128, v4 (R5) at DSD256, v3 (R15) at DSD512, v2
at legacy-precision DSD1024, and `encode.sdm1024.v1.dsd1024` for
binary64 DSD1024. The v2 encoders and the v1 DSD256 replay profile keep their
original modulators; only their linear mastering front end changes to 1.1.2. The v3
DSD64/128 certified front ends are unchanged.

Loud PCM masters may exceed full scale *between* samples. **DSD64 and
DSD128**, which use the mathematically certified switched-resonator modulators,
encode with **unity default gain**. The old modulator-protection 0.9 gain and
0.45 clip ceiling do not apply. In the default warn-and-clip mode, only genuine
interpolated excursions above nominal native full scale (0.5, corresponding to
0 dBFS PCM with reference scaling 0.5) are clipped and reported. The kernel's
independently enforced certified input bound remains 0.5 + 2^-28.

The other modulators do not have that proof. The owner-qualified DSD256 R5
default and the DSD64 SDM-7, SDM-10 and SDM-12 profiles also use unity default
gain and a 0.5 ceiling. The binary64 DSD1024 SDM1024 (SDM-8) encoder uses unity
default gain and a strict 0.5 admission limit: it does not clip, and it refuses
input above 0.5 even in warn mode. R15 DSD512 uses unity gain and a 0.5 ceiling. Explicit v2 DSD512, legacy-precision
DSD1024 and the DSD256 v1 replay profile retain the historical 0.9 default
gain and 0.45 protective ceiling. `--headroom DB` requests an explicit fixed
cut; `--headroom 0` equals the unity-gain default for in-range material.
`--auto-headroom` measures the complete interpolated peak and, when
necessary, applies one common cut across channels: to nominal 0.5 for the
unity-gain encoders or 0.45 for the others. `--dsd-clip error` disables clipping
and fails on input outside the admitted envelope. `--plan` and `--report`
disclose each rate's actual policy. See
[the Phase 01 level-policy decision](docs/dsd/PHASE01_OWNER_LEVEL_POLICY_2026-11-09.md).

For basic conversion, profile selection, supported operations and limitations,
see [Using SoX DSD](docs/dsd/USING_SOX_DSD.md),
[the CLI migration table](docs/dsd/MIGRATION_P15.md) and
[the DSD documentation](docs/dsd/README.md).

### Numerical accuracy

DSD is where we're starting, not where we intend to stop. We also want to
improve the rest of SoX's DSP where better algorithms or more careful
arithmetic can make a real difference: resampling, filtering, gain
processing and other effects.

We care about errors small enough to measure, even when they are too small
to hear. But more bits and more complicated code are not automatically
better. We'll use independent numerical references, difficult test cases
and measurements to find out whether a change actually improves things.
And we'll keep performance in view. The aim is to get as close to the
mathematically intended result as practical, without claiming that a
finite-precision program can be literally perfect.

## Terminology

`sox` means the command-line executable used by SoX DSD; the original SoX project is at [sox.sf.net](http://sox.sf.net)<BR>
`SoX` means the Swiss Army Knife of command-line audio processing in any of its incarnations<BR>
`sox_ng` means the hard fork of `sox-14.4.2` aiming to sanitize `SoX`<BR>
`SoX_ng` means the project to maintain `sox_ng`<BR>
`SoX DSD` means this fork of SoX-NG

## How to get it

Use the SoX DSD source tree or a release archive from this project.
The [SoX-NG repository](https://codeberg.org/sox_ng/sox_ng) and its
[releases](https://codeberg.org/sox_ng/sox_ng/releases) are **upstream
SoX-NG**, not SoX DSD.

### Nix (recommended)

The easiest way to build SoX DSD is with Nix. The source tree is a flake,
and `flake.lock` pins every dependency, so there is nothing else to
install. With flakes enabled, run it without installing:

    nix run github:barstoolbluz/sox_dsd -- --version

or build it from a checkout:

    nix build            # same as .#full
    ./result/bin/sox --version

There are three builds:

- `full` (the default): every optional format library, with FFmpeg
  support. `ffmpeg`, `curl` and `wget` are put on the `PATH` of the
  installed `sox`, so FFmpeg input and URL input work.
- `bare`: no optional codecs and no FFmpeg; a static library. Small and
  quick to build.
- `checked`: `bare`, plus `make check-dsd` run during the build.

Pick one with `nix build .#bare` or `nix build .#checked`.

The `checked` variant runs the DSD suite on the current builder. It tests
scalar and all SIMD tiers that the **CPU and OS can execute** (including the
required saved register state), reporting missing tiers as `SKIP`. It still
compiles and audits available SIMD kernel objects, even when the builder
cannot run them. A supported tier that fails, or is missing from the build,
remains a test failure. Thus `checked` passing on an AVX2-only machine does
not establish AVX-512 executable qualification; use a host with AVX-512F and
AVX512VL (the AVX-512 tier requires both) for that additional coverage.

If flakes are not enabled, add `--extra-experimental-features 'nix-command flakes'`
to each `nix` command.

`nix develop` opens a shell with the autotools, every optional library
and the Python packages the DSD regression suite needs. Inside it, build
as for a git checkout below.

### Releases

For a SoX DSD source release on Unix-compatible systems, extract the
archive, change into its directory, and build it:

    ./configure
    make

Install it:

    sudo make install

The command-line executable is named `sox`. The source still retains
SoX-NG-derived library and header names, including `sox_ng.h` and
`libsox_ng.so`.
The accompanying commands use the standard names `soxi`, `play` and `rec`
(where audio-device support makes `play`/`rec` available). Existing
`soxi_ng`, `play_ng` and `rec_ng` command aliases remain available for
compatibility when symbolic links are enabled. `--disable-symlinks`
suppresses those aliases; `--enable-replace` now controls only optional
library, header, pkg-config and library-documentation compatibility aliases.
This binary-name change does **not** rename the library ABI or the headers.

### Development branches

#### main

From a checkout of this project's source tree, compile it with:

    autoreconf -i
    ./configure
    make

and install it with:

    sudo make install

To build with FFmpeg format support when FFmpeg is installed, add
`--with-ffmpeg` to `./configure`. For DSD-specific regression tests,
run `make check-dsd`.

## Runtime dependencies

If `ffmpeg` is installed on your system, `sox` will be able to read
four dozen more audio formats as well as extract soundtracks from video files.

If `wget`, `wget2` or `curl` are installed, you can fetch URLs as input
streams.

## Build dependencies

To compile a release tarball you will need `make`, and `gcc` or `clang`

To build the git repository you will also need `autoconf`, `automake`
and `libtool`.

To enable all of SoX's optional modules you can install
`ladspa-sdk`
`lame`,
`libao`,
`libfftw3`,
`libflac`,
`libid3tag`,
`libmad`
`libogg`,
`libopus`,
`libopusfile`,
`libpng`,
`libsndfile`,
`libspeex`,
`libspeexdsp`,
`libvorbis`,
`opencore-amr`,
`twolame`,
`wavpack`.

### Debian, Ubuntu, Mint etc.

    apt install gcc make libtool ladspa-sdk libao-dev libasound2-dev libfftw3-dev \
    libgsm1-dev libid3tag0-dev libltdl-dev libmad0-dev libmagic-dev \
    libmp3lame-dev libopencore-amrnb-dev libopencore-amrwb-dev \
    libopusfile-dev libpng-dev libpulse-dev \
    libsndfile1-dev libspeex-dev libspeexdsp-dev libtwolame-dev \
    libvorbis-dev libwavpack-dev

and to run `issues/getissues.sh` and the `makehtml.sh` scripts you will need

    apt-get install jq libtext-multimarkdown-perl

### Fedora, Red Hat, CentOS etc.

    yum install gcc make libtool \
    alsa-lib-devel fftw-devel file-devel flac-devel gsm-devel \
    ladspa-devel lame-devel libao-devel libid3tag-devel \
    libmad-devel libpng-devel libsndfile-devel \
    libtool-ltdl-devel libvorbis-devel opencore-amr-devel \
    opusfile-devel pulseaudio-libs-devel speex-devel speexdsp-devel \
    twolame-devel wavpack-devel

and to run `issues/getissues.sh` and the `makehtml.sh` scripts you will need

    yum install jq multimarkdown

### FreeBSD

    pkg install gcc dmake fftw3 file ladspa libid3tag png \
    flac gsm lame libmad libsndfile libvorbis opencore-amr \
    opusfile speex speexdsp twolame wavpack

but you can almost certainly omit `file` which it wants for `libmagic`
which is installed in a default FreeBSD installation in `/usr/lib`.
If you install it with `pkg`, you get a second copy under `/usr/local`.

You can also install `pulseaudio` `alsa-libs` and `libao`
if you want support for those alternative sound I/O systems.

If you are compiling its development git tree you will also need to

    pkg install autotools libtool

To run `issues/getissues.sh` and the `makehtml.sh` scripts you will need

    pkg install jq multimarkdown

## Upstream SoX-NG

The original SoX-NG code, wiki and issue tracker are at
[codeberg.org/sox_ng/sox_ng](https://codeberg.org/sox_ng/sox_ng).
The following contacts belong to **SoX-NG**, not to SoX DSD.

### Accessibility

You can edit and commit to the upstream code and wiki using Codeberg's web
interface or from the command-line. The command-line is the only way to add
images and attachments to the wiki.

The issues can be downloaded as well as uploaded replacing all remote content
but this risks overwriting changes made via the web interface so for now
it is recommended to edit them on the Codeberg web site.

## README and PDFs

To generate SoX's original README, run `./README.sh` or `make README`

To generate the PDF version of the documentation, `make pdf`
