#!/bin/bash
# Local compact-archive test build, not a configured pinned qualification.
set -euo pipefail
S=$(realpath "$1"); B=$(realpath "$2"); P=$(realpath "$3"); O=$(realpath "$4")
cd "$S"
python tests/dsd/p51/extract-sizing.py src/rate.c "$O/rate-dry.c"
C=(-DHAVE_CONFIG_H -I"$B" -Isrc -I"$O" -O2 -ffunction-sections -fdata-sections -fopenmp -ffp-contract=off -fno-fast-math -fno-lto -fexcess-precision=standard -frounding-math -fno-unsafe-math-optimizations -fno-finite-math-only -fsigned-zeros -ftrapping-math)
for path in p62/legacy-finish p58/legacy-plan p62/legacy-padding-plan p62/padding-envelope; do
 gcc "${C[@]}" "tests/dsd/$path.c" "$P/effects_i_dsp.o" "$P/fifo.o" "$B/libsox_ng.a" -Wl,--gc-sections -Wl,-l:libFLAC.so.14 -Wl,-l:libpng16.so.16 -lz -lm -lpthread -fopenmp -o "$O/${path##*/}"
done
