# SoX DSD

**SoX with first-class Direct Stream Digital support.**

SoX DSD is an independently versioned fork of [SoX-NG](https://codeberg.org/sox_ng/sox_ng), itself a continuation of [SoX](https://sox.sourceforge.net/). It keeps SoX's general-purpose audio conversion, effects, formats, command-line model, and library interfaces. The additional work concentrates on native DSD, controlled DSD/PCM conversion, and measurable numerical quality.

**Current version: 1.1.5**, based on **SoX-NG 14.8.1**. This is the behavior of the 1.1.5 release and the current `main` branch as of December 2026.

## Why this fork exists

SoX already handles a wide range of audio tasks. SoX DSD builds on that foundation rather than replacing it with a DSD-only tool. Its distinguishing work is:

| Area | What SoX DSD adds |
| --- | --- |
| **Native DSD** | DSF and DSDIFF read/write at DSD64, DSD128, DSD256, DSD512, and DSD1024, with native-bitstream repacking when no audio processing is required. |
| **DSD reconstruction and encoding** | Qualified, rate-specific reconstruction filters and noise-shaping encoders with explicit, rate-pinned profile identities. |
| **Transport** | DSD-over-PCM (DoP) packaging without reconstructing audio PCM; native WSD input is also supported. |
| **Predictable routing** | DSD-aware planning distinguishes native repacking from operations that need PCM reconstruction, processing, and re-encoding. |
| **Headroom and diagnostics** | Interpolated-peak handling, explicit and measured headroom, strict clipping policy, JSON preflight plans, and execution reports. |
| **Numerical verification** | Independent references, regression and qualification tests, SIMD checks, and separately published historical evidence. |

The project also pursues better numerical results in conventional PCM processing. That is an engineering direction, **not** a claim that every inherited SoX effect has already been replaced or that more computation automatically produces better audio.

## What works in 1.1.5

### Native rates, files, and transport

| Native rate | One-bit clock | Default DSD-to-PCM output | DoP carrier rate |
| --- | ---: | ---: | ---: |
| DSD64 | 2,822,400 Hz | 88,200 Hz | 176,400 Hz |
| DSD128 | 5,644,800 Hz | 176,400 Hz | 352,800 Hz |
| DSD256 | 11,289,600 Hz | 352,800 Hz | 705,600 Hz |
| DSD512 | 22,579,200 Hz | 352,800 Hz | 1,411,200 Hz |
| DSD1024 | 45,158,400 Hz | 705,600 Hz | 2,822,400 Hz |

- **DSF (`.dsf`) and DSDIFF (`.dff`)** support native DSD reading and writing at all five rates. **WSD is read-only.** DST-compressed DSDIFF is not supported.
- **Native repacking** between DSF and DSDIFF at the same bit clock preserves the one-bit audio stream when no PCM-domain operation is requested. Changing the DSD clock, applying gain or effects, or resampling requires a processing path.
- **DoP** carries DSD bits in a lossless signed 24-bit PCM stream with markers. It is not a DSD-to-PCM audio conversion; the receiver must recognize DoP. File and carrier support do not imply that a particular DAC, player, or connection accepts every rate.
- Channel-layout metadata is handled explicitly. Operations that would lose a known channel identity are not silently treated as lossless native transfers.

### Reconstruction and modulation profiles

- **DSD to PCM:** the default is the qualified **mastering decoder** at every native clock. `--decode mastering` selects the same bank. Its rated passband is 20 kHz for DSD64, 30 kHz for DSD128, 60 kHz for DSD256, 88.2 kHz for DSD512, and 120 kHz for DSD1024. `--decode wideband` selects the qualified **wideband** alternative, subject to the selected PCM output rate and bandwidth policy.
- **PCM to DSD:** the default is the qualified **eighth-order mastering encoder** at all five rates, with its own coefficient tables at DSD512 and DSD1024. `--encode mastering` selects it explicitly.
- **Exact IDs** such as `decode.mastering.dsd64` and `encode.mastering.dsd256` pin a qualified profile to a native rate. An incompatible pin is rejected rather than silently substituted.

Compared with **1.1.4**, 1.1.5 lets a DSD decode write FLAC, WavPack, MP3, MP2, Ogg Vorbis and Opus files, which earlier releases refused, and lets every destination carry mono and stereo without `--dsd-layout-loss warn`; the decoded samples do not change. Compared with **1.1.3**, 1.1.4 continues the DSD stream at both ends of a decode instead of padding it with numeric zero, which removes the click that 1.1.0 to 1.1.3 left at the start and the end of many decodes; only samples near the edges change, and each file costs a fixed extra amount of computation. The `rate` effect's edge extension is more accurate and three of its edge defects are fixed, and the AVX-512 kernel tier now also requires AVX512VL. 1.1.4 also selects the `lut` tier automatically at DSD256, DSD512 and DSD1024, which makes those decodes about 1.5× to 2.8× faster; rare samples can differ by one LSB, at 24-bit output very rarely. Compared with **1.1.2**, 1.1.3 decodes DSD64 and DSD128 with a faster reconstruction tier, `lut`, that evaluates the same filters; at 32-bit output, rare samples can differ from 1.1.2 by one LSB. It also fixes how ACT recordings are told from WAV files and how stdin reaches FFmpeg. Compared with **1.1.1**, 1.1.2 widens the default encoder and decoder passbands at DSD256, DSD512, and DSD1024. At those clocks, default encoded DSD and decoded PCM can change; DSD64/128 and the wideband and legacy routes retain their settings. Compared with **1.1.0**, 1.1.1 uses a different standard decoder, so default decoded PCM can differ between those releases. It also replaces 1.1.0's seventh-order CLANS-7 encoder at DSD512 and DSD1024 with the eighth-order mastering encoder. The older `--decode conservative` and `--decode legacy` aliases, the CLANS-7 encoder, and the versioned profile IDs of earlier releases are no longer supported.

A *qualified* profile has passed the project's release-authorization checks for its stated scope. The term does not promise universal hardware compatibility, unconditional modulator stability, or superiority for every recording. See the [1.1.5](docs/dsd/RELEASE_NOTES_1.1.5.md), [1.1.4](docs/dsd/RELEASE_NOTES_1.1.4.md), [1.1.3](docs/dsd/RELEASE_NOTES_1.1.3.md) and [1.1.2](docs/dsd/RELEASE_NOTES_1.1.2.md) release notes.

### Level conventions and conversion gain

PCM and DSD use different level conventions. Under the [SACD standard](https://www.sonicstudio.com/pdf/dsd/SACD_SignalPropertiesV13.pdf), 0 dB SACD corresponds to 50% of the theoretical maximum DSD signal amplitude, while peaks may reach approximately 71.4% of that maximum (+3.1 dB SACD; −2.92 dBFS PCM).

When encoding, SoX DSD follows this reference convention at all supported DSD rates: it maps PCM full scale (0 dBFS) to 0 dB SACD (50% of the theoretical maximum DSD amplitude) before applying the default attenuation described under [Default encoder and stability](#default-encoder-and-stability) below.

DSD and PCM converters adjust level in both directions as part of a mastering workflow.

PCM-to-DSD conversion normally leaves headroom: the [HQPlayer user manual](https://sonore.us/HQPlayer-manual.pdf) (version 3.14), for example, recommends setting the player's digital volume control to −3 dB or lower, that is, attenuating the PCM signal by at least 3 dB before conversion, to avoid overloading the modulator. A decoder that maps the full 100% DSD amplitude to PCM full scale reproduces 0 dB SACD at −6.02 dBFS, so DSD-to-PCM conversion or playback workflows often add 6.02 dB of gain to restore PCM-equivalent loudness. During decodes, SoX DSD adds 6.02 dB _only_ if you pass `--dsd-level sacd`.

**Note:** Many SACDs peak _above_ 0 dB SACD, up to and sometimes beyond the +3.1 dB SACD limit, which results in clipping when used with `--dsd-level sacd`. SoX DSD warns when it clips, or stops instead with `--dsd-clip error`.

### Default encoder and stability

By default, SoX DSD uses a qualified eighth-order mastering encoder based on SDM-8 at all five DSD rates. [Empirical research](docs/dsd/NOISE_SHAPER_BENCH_2026-11-07.md) demonstrates that SDM-8 delivers best-in-class in-band noise performance, outperforming all alternatives on this measure. The original SoX noise shapers (`sdm-4` to `sdm-8` and `clans-4` to `clans-8`) remain available; see the last item in the list below.

Eighth-order noise shapers have a known Achilles heel, however: they can become unstable with unusually demanding, sustained signals, such as near-full-scale DC or high-level test tones. This behavior is mostly confined to the test bench—in point of fact, near-full-scale DC is uncommon in real-world music—and has been [documented in combination with earlier DSD-capable SoX builds](https://archimago.blogspot.com/2021/10/measurements-look-at-dsd-and-using-sox.html). However, empirical testing shows that it can and does occur with real-world music, too.

By default, then, SoX DSD maps full-scale PCM to 45% of theoretical maximum DSD modulation (equivalent to −6.936 dBFS PCM), rather than 50%. This 0.915 dB cut keeps SDM-8 within its qualified operating range. **In the first place, it lowers the overall signal level without compressing the music's dynamics; in the second, SDM-8 more than recovers it:** its in-band noise floor is lower than every other shaper's at every DSD rate, by at least 5 dB at DSD64 and at least 15 dB from DSD256 up. Even after the cut, the default encoder has more in-band dynamic range than any other shaper design. Full stop.

Our [noise-shaper research](docs/dsd/NOISE_SHAPER_BENCH_2026-11-07.md) demonstrates exceptionally low noise with the default SDM-8-based mastering encoder within the audio band: At DSD64, the default encoder's in-band noise floor is about 141 dB below full scale (121 dB below a −20 dBFS test tone), comparable to 23-bit PCM. At higher DSD rates, the measured signal-to-noise ratio was substantially greater, eventually reaching the limits of the experiment's 32-bit signal path. The DSD512 and DSD1024 coefficient tables added in November 2026 lowered the default encoder's noise on digital silence further, from −252.3 to −261.8 dBFS at DSD512 and from −256.7 to −302.8 dBFS at DSD1024; with music or test tones it still reaches that 32-bit limit.

The stability margin is backed by real-music testing. Without it, at unity gain, we encoded the same 200 tracks at DSD64, DSD128 and DSD256, each once at its original level and once normalized to a 0 dBFS peak. Six of those 1,200 encodes, all at DSD256, drove the SDM-8-based encoder unstable. In each case SoX DSD detected the instability and stopped with an error instead of writing a damaged file. With the 0.915 dB cut, all 1,200 encodes completed. At DSD512 and DSD1024, the SDM-8-based encoder with `--headroom 0` is likewise **not** guaranteed stable for full-scale inputs. `--headroom 0` also clips more, not less, because it raises the level against the same ceiling. The [user guide](docs/dsd/USING_SOX_DSD.md) explains the policies and their limits.

The cut is a stability margin, not clipping protection. A PCM file can stay below 0 dBFS at every stored sample yet overshoot between samples once it is upsampled, and with ordinary masters this is common. In our 200-track test set, 62 tracks (31%) clipped at their original level: 48 of 100 CD tracks and 14 of 100 hi-res tracks. Normalized to a 0 dBFS sample peak, 160 of 200 clipped at DSD64, 172 at DSD128, 193 at DSD256, and 198 at DSD512 and DSD1024. By default SoX DSD clips those peaks and issues a warning; separate safeguards detect modulator instability.

### Controlling headroom and clipping

To avoid clipping across an album, choose one fixed cut with `--headroom DB` and use it for every track. This overrides the default 0.915 dB cut rather than adding to it, so `--headroom 2` means 2 dB in total. The `--auto-headroom` switch also avoids clipping, but it measures each file on its own and gives each its own cut, which changes the levels of tracks relative to one another. Use it for single tracks. To find an album's cut, run each track once with `--auto-headroom --report FILE` at the target rate and take the largest `headroom_applied_db`. If none exceeds 0.915 dB, the default cut already avoids clipping. The [user guide](docs/dsd/USING_SOX_DSD.md#encoding-an-album) shows the commands.

- `--headroom DB` replaces the implicit cut with an explicit fixed attenuation.
- `--auto-headroom` measures the full interpolated signal and chooses, for each file, the smallest non-amplifying, shared multichannel cut that stays within the warning ceiling. It needs additional passes and temporary storage.
- `--dsd-clip error` rejects overloads instead of clipping. It keeps the same 0.915 dB default cut at every rate. Modulator state and numerical guards remain active under every policy.
- The original SoX noise shapers are selected with the effects `rate -v RATE sdm -f NAME`, placed after the output file. NAME is a shaper such as `clans-7`; RATE is the DSD rate in Hz (2822400 for DSD64, 5644800 for DSD128, and so on) and must match the output rate given with `-r`. For example: `sox master.wav -r dsd128 master.dsf gain -2 rate -v 5644800 sdm -f clans-7`. This route bypasses the default encoder and its safeguards:
  - It applies no default cut: PCM full scale maps to 0 dB SACD. To attenuate, put `gain -DB` before `rate`; the example lowers the level by 2 dB. SoX DSD added `--headroom` and `--auto-headroom` to set the level of its own default encoder. The original SoX `sdm` effect has no such controls, so SoX stops with an error if you give either option on this route.
  - The `rate` effect clips interpolated peaks above PCM full scale and reports them with SoX's ordinary "rate clipped" warning. `--dsd-clip error` has no effect.
  - It does not check for modulator instability unless you pass `--sdm-guard=on` before the input file.
  - The shapers were designed for DSD64, DSD128 and DSD256. At DSD512 and DSD1024, this route uses their DSD256 coefficients.

## Start converting

SoX DSD retains the ordinary SoX command structure:

```text
sox [options] input [output-options] output [effects]
```

Most DSD operations need no DSD-specific switches:

```sh
# Native DSD to 24-bit PCM
sox concert.dsf -r 96000 -b 24 concert.wav

# PCM to native DSD128 with the default qualified encoder
sox master.wav -r dsd128 master.dsf

# Repack native DSD without decoding or re-encoding
sox concert.dsf concert.dff

# Package native DSD as DoP in a 24-bit WAV carrier
sox --dop concert.dsf concert-dop.wav

# Measure one track's interpolated peaks and apply only the cut it needs
sox --auto-headroom master.wav -r dsd256 master.dsf

# Encode an album with one fixed cut (1.8 dB in total, replacing the default)
for f in album/*.wav; do sox --headroom 1.8 "$f" -r dsd256 "${f%.wav}.dsf"; done

# Inspect the intended DSD processing graph without writing audio
sox --plan concert.dsf concert.wav

# Convert and save the actual processing details as JSON
sox --report conversion.json concert.dsf concert.wav
```

For advanced selection:

```sh
# Choose qualified wideband reconstruction
sox --decode wideband concert.dsf -r 176400 wideband.wav

# Pin the mastering encoder to DSD512
sox --encode encode.mastering.dsd512 master.wav -r dsd512 pinned.dsf

# Reject interpolated overload rather than clipping it
sox --dsd-clip error --auto-headroom master.wav -r dsd128 strict.dsf
```

Use `sox --help-dsd` for a short DSD reference. The full [Using SoX DSD](docs/dsd/USING_SOX_DSD.md) guide covers PCM clock selection, native versus reconstructed processing, DoP restrictions, layout controls, decoder bandwidth, the `dsdpcm`/`pcmdsd` effects, and profile compatibility.

## Build and install

### Nix

The repository includes a pinned flake. With Nix flakes enabled:

```sh
nix build                 # full build, with optional format support
./result/bin/sox --version

nix build .#bare          # smaller build, without optional codecs or FFmpeg
nix build .#checked       # bare build plus the DSD checks
```

On Apple silicon, `.#checked` currently fails in one legacy-encoder test (1.1.4 release notes, "aarch64 and macOS"); on aarch64 Linux the same test fails outside Nix. The other packages do not run the tests.

`nix run github:barstoolbluz/sox_dsd -- --version` runs the full variant from the hosted source. The full Nix package also places FFmpeg and URL-fetch helpers on the executable's runtime `PATH`.

### Source release

A release archive includes generated Autotools files:

```sh
./configure
make
make check
sudo make install
```

### Git checkout

A development checkout needs a C compiler, Make, Autoconf, Automake, and Libtool:

```sh
autoreconf -i
./configure
make
make check
```

Add `--with-ffmpeg` to `./configure` when FFmpeg format support is wanted and available. Optional codec libraries depend on the formats you want. See [INSTALL](INSTALL), [README-cmake.md](README-cmake.md), and [README.win32](README.win32) for alternative build environments.

The executable is **`sox`**, alongside the familiar `soxi`, `play`, and `rec` commands where supported. The inherited library/header names remain **`libsox_ng`** and **`sox_ng.h`**; this fork has not renamed the library ABI. Compatibility command aliases may be installed where symlinks are enabled.

## Tests and reproducibility

The ordinary SoX tests and DSD-specific checks coexist:

```sh
make check                     # inherited SoX regression suite
make check-dsd-cli             # DSD CLI, release, and loud-encode acceptance
make check-dsd-release-112     # 1.1.2 profile and compatibility regressions
make check-dsd-lut             # lut reconstruction tier equivalence
make check-dsd-edges           # decoder edge continuation: predictor and idle-edge contracts
make check-dsd-destinations    # decodes to FLAC, WavPack, AIFF, AU, MP3, MP2, Vorbis, Opus
make check-sync                # upstream-sync regressions, including ACT and FFmpeg input
make check-dsd-optimization    # DSD numerical and optimization checks
make check-dsd                # DSD phase runner (defaults to P18)
```

The DSD phase suite uses Python 3 and, for numerical checks, `numpy`, `scipy`, and `mpmath`. Its CPU-specific checks exercise only the instruction-set tiers supported by the running machine. A pass on one host does not certify unexecuted CPU tiers, hardware transports, or private media collections.

`tests/dsd/` groups executable checks, native probes, phase studies, qualification tools, benchmarks, generators, fixtures, numerical references, and shared support code. Run outputs go under `.dsd-check-results/` or a caller-specified `DSD_RESULTS` directory, not into tracked evidence. See [tests/dsd/README.md](tests/dsd/README.md) and [Qualification](docs/dsd/QUALIFICATION.md).

The repository cleanup after 1.1.1 also restored the original identities of untouched upstream commits, retained the release tags, and moved historical receipts and repository-rewrite utilities into **separate release evidence/tooling assets**. The in-tree `scripts/` directory contains the eight inherited SoX-NG scripts. That separation keeps the source and build inputs available without treating historical results as fresh test executions.

## Documentation

- [Using SoX DSD](docs/dsd/USING_SOX_DSD.md): practical commands and behavior.
- [1.1.5 release notes](docs/dsd/RELEASE_NOTES_1.1.5.md): DSD decodes to FLAC, WavPack and lossy codecs; stereo to every destination.
- [1.1.4 release notes](docs/dsd/RELEASE_NOTES_1.1.4.md): no click at the start and end of DSD decodes, `rate` edge fixes, AVX-512 tier needs AVX512VL.
- [1.1.3 release notes](docs/dsd/RELEASE_NOTES_1.1.3.md): the `lut` reconstruction tier, ACT/WAV detection and FFmpeg input fixes.
- [1.1.2 release notes](docs/dsd/RELEASE_NOTES_1.1.2.md): revised default bandwidths and release evidence limits.
- [1.1.1 release notes](docs/dsd/RELEASE_NOTES_1.1.1.md): prior release behavior and historical evidence.
- [DSD documentation index](docs/dsd/README.md): engine design, API-related behavior, profiles, and technical contracts.
- [CLI migration table](docs/dsd/MIGRATION_P15.md): earlier SoX DSD option spellings.
- [Qualification](docs/dsd/QUALIFICATION.md): executable checks and the boundaries of the historical evidence.
- [Upstream relationship](docs/UPSTREAM.md): separate versioning and the intended SoX-NG merge model.

## Relationship to SoX and licensing

SoX DSD stands on the work of SoX, SoX-NG, their contributors, and the libraries used by optional formats. **The upstream SoX-NG repository and its releases are not SoX DSD releases.** This fork retains upstream source structure where future merges expect it and versions its own work independently.

SoX is distributed under the **GNU General Public License, version 2**; individual files may carry other compatible notices. See [COPYING](COPYING) and [AUTHORS](AUTHORS).
