#!/bin/bash
# Local compact archive overlay, not a configured or pinned build.
set -euo pipefail
S=$(realpath "$1"); B=$(realpath "$2"); O=$(realpath "$3"); T=$(realpath "$4")
bash "$S/tests/dsd/p63/build-local.sh" "$S" "$B" "$O" "$(dirname "$T")/p63"
cd "$S"
C=(-DHAVE_CONFIG_H -I"$B" -Isrc -Isrc/sdm12/predictive -O2 -g -fopenmp -ffp-contract=off -fno-fast-math -fno-lto -fexcess-precision=standard -frounding-math -fno-unsafe-math-optimizations -fno-finite-math-only -fsigned-zeros -ftrapping-math)
gcc "${C[@]}" -c src/wav.c -o "$O/wav.o"
gcc "${C[@]}" -c "$T/wav-inject.c" -o "$O/wav-inject.o"
L=("$B/exp10.o" "$B/libsox_ng.a" -Wl,--wrap=fopen -Wl,--wrap=fstatvfs -Wl,--wrap=statvfs -Wl,--wrap=posix_fallocate -Wl,-l:libFLAC.so.14 -Wl,-l:libpng16.so.16 -lz -lm -lpthread -fopenmp)
gcc "$O/"*.o "${L[@]}" -o "$O/sox"
for n in file-hold wav-unknown metadata-memory; do
 gcc "${C[@]}" "$T/$n.c" $(find "$O" -maxdepth 1 -name '*.o' ! -name sox_ng.o | sort) "${L[@]}" -o "$O/$n"
done
