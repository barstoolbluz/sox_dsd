# Zero spill in SoX DSD 2.0.0

Owner contract, 2026-12-28. This is a numerical-output contract, not a
claim that a one-bit modulator's output bits remain unchanged after its
input changes at an edge. Compare PCM at the output or admitted encoder
input, at the applicable int32 or binary64 representation, word for word.

## Reference and zone

* DSD decoding: the pre-edge-fix numeric-zero boundary computation of
  R15 (52bb95f7), with the same source, rate and effect graph.
* Public rate effect (including PCM input): R15-C, R15 plus only the
  flow_rate history hunks of edge-fix patch 02. It retains Vorbis LPC.
  Patch 04's tapered edge predictor supplies the continued lane.
* R15's own rate tail depends on --buffer; the corrected history in
  R15-C removes that dependence. The owner evidence records 3–6 distinct
  R15 outputs across eight buffers, one for R15-C and the paired head.
* The zone is the source-derived edge reach propagated in sample-time
  through each literal FIR support, plus each effect's delay or settle
  length. Convert between clocks and round outward to whole samples.
  FFT block extent is not filter support and cannot enlarge the zone.
* A recursive response settles when its response to a change decays by
  2^-64. At and beyond the derived splice the reference word is selected.
  A single differing word outside the zone is a defect.
* A leading edge can change later modulator state; compare admitted
  modulator words, not DSF bitstream equality. Same-rate repacks have
  no encoder. Where R15 refuses a newly supported route, there is no
  historical output; the test-only numeric-zero decoder provides the
  reference computation for the supported route.

## Reference lane

The source opens a pair of continued and reference streams; the sink
publishes the selected continued words. A supported effect either keeps
the pair directly or computes both values and splices at derived reach.

| Class | Effects / behavior |
|---|---|
| Source | input combiner or explicit dsdpcm; opens the pair |
| Sink | output; publishes the continued lane only |
| Encoder | pcmdsd; consumes paired PCM and ends the lane |
| Pass | stat, stats, noiseprof, dsdstat, spectrogram |
| Native | rate; paired finite stages, literal FIR support |
| Double | vol, gain, trim, pad, fade, repeat, reverse, norm, upsample, downsample, contrast, saturation, dcshift, echo, echos, chorus, stretch, overdrive |
| Double | allpass, band, bandpass, bandreject, bass, treble, equalizer, highpass, lowpass, deemph, riaa, biquad, phaser, sinc, fir, firfit, hilbert, loudness; local non-noise-shaping dither |
| Shadow | remix, channels, swap, oops, earwax, compand, reverb, delay |
| Unpaired | Owner-accepted effects below; reference becomes continued, with a diagnostic at -V3 |

The input combiner supports concatenate, mix, merge, multiply and input
volume, including mixed PCM and DSD. The decoder and encoder carry the
pair through private SRC, packed and stereo pumps, and checkpoints.

The binary64 effects graph (`--precision 64`, `src/dsd_f64_chain.c`) keeps the
same classes: biquads, TPDF dither, vol, gain, trim, pad and fade are double,
remix and channels are shadow, rate is native, noise-shaped and automatic
dither are unpaired. The decoder gives both streams whenever a filter, a rate
effect or an encoder follows; words are compared as binary64.

## Reach and settle providers

* Decoder: source edge length and paired numeric-zero reconstruction;
  private SRC stages use literal support.
* FFT FIR: retain the continued convolution word only when its literal
  tap window includes a changed input. Direct half-band and polyphase
  stages carry both computations.
* dft_filter supplies ahead/behind support for sinc, fir, firfit and
  hilbert. Echo, echos and chorus provide delay reach. Delay, trim and
  other indexing effects carry their respective stream positions.
* Biquad, compand, phaser and reverb supply settle lengths; overdrive uses
  the decay of its .995 DC blocker. The lane
  selects reference after the response's 2^-64 decay criterion.
* The comparison tools record the bound, changed-word count and head
  and tail reach; the owner tables are not a substitute for local tests.

## Owner-accepted unpaired effects (G3, 2026-12-30)

These retain the existing unpaired class, the -V3 diagnostic and the
continued-to-reference copy. No new flag or state is involved.

* Noise-shaped dither (-s/-f) and automatic dither (-a): unbounded feedback
  or RNG divergence.
* Silence, vad, tempo, pitch and splice: content-dependent sample positions.
* Bend: accumulated phase; noisered: thresholded, non-uniform contraction.
* Dolbyb, speexdsp, ladspa, softvol, synth and sdm: arbitrary external or
  unbounded state.
* Noncontractive flanger (lsx_flanger_lane_pairable refuses the variant);
  multiband or delayed mcompand (uncertified crossover or delay).

The low-level sdm class is tested through the library lane at the native
PCM clock because the public DSD planner refuses this graph before lane
admission. Delayed mcompand retains its existing flow refusal. Other
unpaired cases are proposed for owner disposition in OI-W2-08.

## Deferred

* OI-W2-05 (2.0.1): combine sequence.
* OI-W2-06 (2.0.1): some single-instance double-lane effects count
  reference clips too; audio unaffected. Echo in the lane prints its
  "output may saturate" advisory twice as often (stderr only, audio
  identical; P77 ECHO_DIAGNOSTIC.txt).
* OI-W2-02 (1.1.x): separately qualified backport after 2.0.0;
  published releases unchanged.

## Owner cost observations (60 s inputs)

Source: evidence/cost-final-summary-2026-12-28.tsv in owner supply.
Wall seconds and peak RSS MB; owner-host evidence, not local timing.

| Route | P75 s | Series s | Change | P75 MB | Series MB |
|---|---:|---:|---:|---:|---:|
| dsd64.plain | 5.98 | 6.04 | +1.0% | 7.8 | 10.3 |
| dsd64.r48000 | 6.16 | 6.22 | +1.0% | 9.3 | 12.8 |
| dsd64.x48000 | 6.43 | 7.22 | +12.3% | 10.9 | 16.0 |
| pcm.r192000 | 0.30 | 0.31 | +3.3% | 7.2 | 9.3 |
| pcm.r44100 | 0.09 | 0.10 | +11.1% | 6.3 | 6.7 |
| pcm.r48000 | 0.14 | 0.16 | +14.3% | 6.3 | 7.8 |
