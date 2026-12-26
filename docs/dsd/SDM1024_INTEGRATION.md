# Binary64 DSD1024 SDM-8

The sole new DSD1024 encoder is `sdm1024` (`encode.sdm1024.v1.dsd1024`), frozen tree-sum controller `a2d3a44c9d11d956` from the December 5 R10 research checkpoint. Explicit binary64 PCM-to-DSD1024 uses it by default:

```bash
sox --precision 64 input.wav -r dsd1024 output.dsf
sox --precision 64 --encode sdm1024 input.wav -r dsd1024 output.dff
```

These are development-candidate routes, not a release-qualification claim. Legacy PCM precision (including ordinary auto selection) retains its original DSD1024 implementation. The SDM-8 selector requires `--precision 64`. No alternative research controller is installed. The historical exact profile remains available only through the compatible legacy route.

The frozen coefficient words and complete selected registry row are in `src/sdm1024/`. Native admission is signed binary64 at unity SACD gain (PCM peak 1 -> native 0.5), unless the caller explicitly requests existing headroom processing. The native modulator does not clip, attenuate, recover or substitute a controller. A rejected native frame terminates encoding; the stereo path exposes only the common committed prefix. Explicit headroom remains governed by the existing front-end policy. Release qualification remains pending in machine-readable reports.

The scalar reference and strict byte kernels share the same controller law. The default dispatcher uses existing CPU/OS feature checks; it never automatically chooses the unqualified ARM NEON kernel or explicit FMA tier. Channel grouping occurs at the binary64 coordinator, with two-channel native execution and a mono tail. The implementation uses local per-encoder state and existing format/streaming infrastructure.

`SOX_DSD_SDM1024_BACKEND=portable|avx|avx2|vl|fma|zmm|neon` selects an available execution tier for controlled testing (not a different shaper). Unavailable forced tiers fail closed. `vl` and `zmm` both need AVX-512F and AVX512VL (the `zmm` object, although compiled for AVX-512F, contains AVX512VL instructions emitted by GCC). Leave the variable unset for ordinary automatic dispatch. The test target `make check-dsd-sdm1024` checks actual admitted native input, bit output, committed states, EOF, rejection, precision and selector routing, reports and container packing. `tests/dsd/qualify_sdm1024.py` adds native fixture parity and timing with the supplied original R10 archive. It is a differential runner, not a spectral meter or a replacement for the original research metrology.

See the delivery report and unsigned owner amendment for outstanding gates, performance, spectral deviations and required owner authorization. Do not bypass the immutability guard.
