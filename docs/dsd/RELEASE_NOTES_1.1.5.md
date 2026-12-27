# SoX DSD 1.1.5 release notes

1.1.5 lets a DSD decode write FLAC, WavPack, MP3, MP2, Ogg Vorbis and Opus
files, and lets every destination carry mono and stereo without
`--dsd-layout-loss warn`. The flake's `full` package now writes Opus. The
decoded audio does not change: a decode to FLAC, WavPack, AIFF or AU gives
the samples of the same decode to WAV. No filter, profile, passband,
stopband, default rate, gain or profile ID changes. Upstream base is still
sox_ng 14.8.1.

## Decodes to FLAC, WavPack and lossy codecs

Since 1.1.0 a DSD decode could write only a destination that accepts a
plain PCM encoding (signed or unsigned integer, or floating point). FLAC,
WavPack, MP3, MP2, Vorbis and Opus have encodings of their own in SoX, so
`sox in.dsf out.flac` failed with "DSD routing: destination cannot encode
the selected DSD/PCM format", and so did every front end that hands SoX
such a command. A PCM input was not affected.

- **FLAC and WavPack** get the codec's integer encoding, 24-bit unless
  `-b` gives another precision that the codec writes (FLAC 8, 16 or 24;
  WavPack 8, 16, 24 or 32). `-C` sets the compression as for PCM input.
- **MP3, MP2, Vorbis and Opus** have no sample precision. `-b` with them
  is refused before output, as is every encoding or precision that a
  destination cannot write; for PCM input SoX ignores it with a warning.
- **Rates.** The MP3, MP2 and Opus writers accept rates up to 48 kHz. A
  DSD decode gives 44.1 kHz or more, so of their rates it can reach only
  44.1 and 48 kHz (MP3, MP2) or 48 kHz (Opus). For PCM input SoX
  substitutes the lowest higher rate in the writer's list, else the
  highest, and warns. A DSD decode now gets the same rate and warning
  ("mp3 can't encode at 88200Hz; using 48000Hz"), 48 kHz for every default
  decode; it is planned as if `-r 48000` had been given, and `--plan`
  shows that rate as requested. A `rate` effect at a higher rate gets the
  same substitution; an explicit `-r` that the writer cannot use is
  refused. For MP3 and MP2, give `-r 44100` for 44.1 kHz. This applies to
  every writer with a list of rates: a decode to CDDA (`.cdr`) now gets
  44.1 kHz.
- **Codec limits** are checked before the file is created: FLAC holds at
  most 8 channels and a sample rate of 1,048,575 Hz (a wideband decode of
  DSD1024, 1,411,200 Hz, is refused), libvorbis encodes at most 255
  channels and 200 kHz (the default decodes of DSD256 to DSD1024, 352.8
  and 705.6 kHz, need `-r`), MP3 and MP2 at most 2 channels, the Opus
  writer at most 8. The writers check these only when they start, after
  creating the file.
- If a writer still refuses when it starts (an invalid `-C`, for
  example), `sox` now removes the empty file that it created. It does not
  follow or remove a symbolic link, and it does not remove a file that
  existed before, which the failed open has emptied, as with PCM input.
  PCM input keeps the old behaviour.
- Other formats with their own encodings (GSM, AMR, ADPCM and others) are
  still refused.

## Opus in the flake's `full` package

The `full` package linked libopus and opusfile but not libopusenc, so it
read Opus files and could not write them. It now links libopusenc (0.3,
from nixpkgs). The flake passes the two `include/opus` directories that
`opusenc.h` needs, because `configure` adds them only to `-I` directories
in `CFLAGS`. The Opus writer had not been built in this project before;
it had four defects, now fixed: it crashed when the output had no
comments (`--comment ""`), passed a write-error message as a format
string, leaked the encoder on its failure paths without giving their
reason, and reported success after a failed drain or page write.

## Channel layout

DSF and DSDIFF files name their channels' speakers, and since 1.1.0 a
decode has refused to drop those names unless `--dsd-layout-loss warn`
was given. Only WAV, which has a speaker mask, could carry them, so even
`sox in.dsf out.aiff` and `sox in.dsf -n stat` needed the option.

- Every destination now carries mono and stereo (left, right), raw PCM
  included.
- FLAC also carries the orders that libFLAC assumes for 3, 4, 5, 6 and 8
  channels, because SoX writes no channel mask to FLAC: quad (FL FR BL BR)
  and 5.1 with side channels (FL FR FC LFE SL SR), for example. A DSF 5.1
  file names back left and right (BL BR), so it goes to FLAC only with
  `--dsd-layout FL,FR,FC,LFE,SL,SR` or `--dsd-layout-loss warn`.
- WavPack carries the order of the mask that SoX writes for more than two
  channels, (1 << channels) - 1: 5.1 with back channels has that order,
  quad does not.
- Other named layouts still need `--dsd-layout-loss warn` where the
  destination does not state their order: for example 5.1 to AIFF, Vorbis
  or the null output, quad to WavPack.
- With that option, 3 to 8 channels to Vorbis or Opus are written in
  their source order, but these codecs define their own order (for 5.1:
  FL, FC, FR, BL, BR, LFE), so players assign other speakers to them. This
  was so for Vorbis before 1.1.5. A fix is planned for a later release.

## Notes

- W64 and CAF are written by libsndfile, which truncates to 24 bits where
  SoX's WAV writer rounds. A 24-bit decode to them differs from the decode
  to WAV by -1 LSB in about half the samples; plain SoX does the same
  with a 32-bit PCM input and `-D`. 16-bit decodes, which are dithered
  first, are identical. A fix is planned for a later release.
- Known issue, as in 1.1.4: `check-sdm-guard-policy` fails on aarch64 at
  one `rate -v` case, so `nix build .#checked` fails on Apple silicon
  (1.1.4 release notes, "aarch64 and macOS").

## Tests

- New: `make check-dsd-destinations`, run by `check-dsd`. Decodes to FLAC,
  WavPack, AIFF and AU must equal the same decode to WAV in samples, rate,
  channels, precision and length: from stereo DSF with no options,
  `-b 16`, `-r 44100`, `--decode wideband` and `-b 16 ... rate -u 88200`, and
  from stereo DSDIFF, mono DSF, and 5.1 DSF to WavPack and (with side
  channels) FLAC. MP3, MP2, Vorbis and Opus decodes must have the expected
  rate and channels, the rate warning where due, and a level within 1 dB
  of the decode to WAV at that rate; a sequence of DSD64 and DSD128 to MP3
  gets one rate. Refusals must give their reason and create no file. A
  format that the build cannot write is skipped, but not a codec that the
  build's `soxconfig.h` names.
