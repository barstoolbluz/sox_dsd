#!/bin/bash
# Compact archive overlay, not a configured or pinned SoX build.
set -euo pipefail
S=$(realpath "$1"); B=$(realpath "$2"); O=$3
mkdir "$O"; O=$(realpath "$O")
cd "$S"
C=(-DHAVE_CONFIG_H -I"$B" -Isrc -Isrc/sdm12/predictive -O2 -g -fopenmp -ffp-contract=off -fno-fast-math -fno-lto -fexcess-precision=standard -frounding-math -fno-unsafe-math-optimizations -fno-finite-math-only -fsigned-zeros -ftrapping-math)
for n in libsox_i sox_ng formats formats_i effects effects_i_dsp rate fifo dsd dsd_f64 dsd_f64_decode dsd_decode dsd_public pcm_f64 pcm_f64_io pcmdsd dsf dsdiff dsd_plan dsd_layout dsd_packed dsd_edge dsd_sdm7 dsd_sdm12 wav sdm gain repeat reverse; do
 gcc "${C[@]}" -c "src/$n.c" -o "$O/$n.o"
done
gcc "${C[@]}" -mavx2 -c src/dsd_kernels_avx2.c -o "$O/dsd_kernels_avx2.o"
gcc "${C[@]}" -mavx512f -mavx512dq -mavx512vl -mavx2 -c src/dsd_kernels_avx512.c -o "$O/dsd_kernels_avx512.o"
gcc "${C[@]}" -c tests/dsd/p63/memory-snapshot.c -o "$O/snapshot.o"
L=("$B/exp10.o" "$B/libsox_ng.a" -Wl,--wrap=fopen -Wl,-l:libFLAC.so.14 -Wl,-l:libpng16.so.16 -lz -lm -lpthread -fopenmp)
gcc "$O/"*.o "${L[@]}" -o "$O/sox"
mapfile -t objects < <(find "$O" -maxdepth 1 -name '*.o' ! -name sox_ng.o | sort)
for n in graph-memory graph-wav-unknown; do
 gcc "${C[@]}" "tests/dsd/p65/$n.c" "${objects[@]}" "${L[@]}" -o "$O/$n"
done
gcc "${C[@]}" tests/dsd/p65/adapter-memory.c "${objects[@]}" -Wl,--wrap=sox_dsd_decoder_create "${L[@]}" -o "$O/adapter-memory"
gcc "${C[@]}" -c tests/dsd/p65/wav-inject.c -o "$O/graph-inject.o"
gcc "${C[@]}" -c tests/dsd/p64/wav-inject.c -o "$O/native-inject.o"
gcc "$O/sox_ng.o" "${objects[@]}" "$O/graph-inject.o" -Wl,--wrap=posix_fallocate "${L[@]}" -o "$O/sox-graph-wav"
gcc "$O/sox_ng.o" "${objects[@]}" "$O/native-inject.o" -Wl,--wrap=posix_fallocate -Wl,--wrap=fstatvfs -Wl,--wrap=statvfs "${L[@]}" -o "$O/sox-native-wav"
for n in admission effect-spool; do
 gcc "${C[@]}" "tests/dsd/p66/$n.c" "${objects[@]}" "${L[@]}" -o "$O/$n"
done
