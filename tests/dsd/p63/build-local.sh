#!/bin/bash
# Local compact archive overlay, not a configured or pinned build.
set -euo pipefail
S=$(realpath "$1"); B=$(realpath "$2"); O=$(realpath "$3"); T=$(realpath "${4:-$S/tests/dsd/p63}")
cd "$S"
C=(-DHAVE_CONFIG_H -I"$B" -Isrc -Isrc/sdm12/predictive -O2 -g -fopenmp -ffp-contract=off -fno-fast-math -fno-lto -fexcess-precision=standard -frounding-math -fno-unsafe-math-optimizations -fno-finite-math-only -fsigned-zeros -ftrapping-math)
for n in libsox_i sox_ng formats formats_i effects effects_i_dsp rate fifo dsd dsd_f64 dsd_f64_decode dsd_decode dsd_public pcm_f64 pcm_f64_io pcmdsd dsf dsdiff dsd_plan dsd_layout dsd_packed dsd_edge dsd_sdm7 dsd_sdm12; do
 gcc "${C[@]}" -c "src/$n.c" -o "$O/$n.o"
done
gcc "${C[@]}" -mavx2 -c src/dsd_kernels_avx2.c -o "$O/dsd_kernels_avx2.o"
gcc "${C[@]}" -mavx512f -mavx512dq -mavx512vl -mavx2 -c src/dsd_kernels_avx512.c -o "$O/dsd_kernels_avx512.o"
gcc "${C[@]}" -c "$T/memory-snapshot.c" -o "$O/snapshot.o"
gcc "$O/"*.o "$B/exp10.o" "$B/libsox_ng.a" -Wl,--wrap=fopen -Wl,-l:libFLAC.so.14 -Wl,-l:libpng16.so.16 -lz -lm -lpthread -fopenmp -o "$O/sox"
