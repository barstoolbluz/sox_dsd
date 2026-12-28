#!/bin/sh
# Run on a configured static-only build with built-in FLAC/Vorbis/WavPack.
set -eu
build=$1
for codec in HAVE_FLAC HAVE_OGG_VORBIS HAVE_WAVPACK; do
    grep -q "^#define $codec 1$" "$build/src/soxconfig.h"
done
make -C "$build/test" dsd_test_io dsd_test_edge dsd_test_decode sox_p10_candidate
