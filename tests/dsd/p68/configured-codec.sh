#!/bin/bash
# Run physical callback controls against actual configured static archives.
# Scope: one enabled codec, each compiler in a separate build. No timings.
set -euo pipefail
S=$(realpath "$1"); B=$(realpath "$2"); E=$(realpath "$3"); cc=$4; codec=$5
mkdir -p "$E"
cd "$B/src"
printf 'print-sox-ldadd:\n\t@echo $(sox_LDADD)\n' > "$E/print-sox-ldadd.mk"
extra=$(make -s --no-print-directory -o Makefile -f Makefile -f "$E/print-sox-ldadd.mk" print-sox-ldadd)
extra=${extra/libsox_ng.la/}
printf '%s\n' "$extra" > "$E/ldadd.txt"
probe() {
  local name=$1 src=$2 wraps=$3; shift 3
  # CPPFLAGS/LDFLAGS are from the supplied dependencies/tools environments.
  bash "$B/libtool" --mode=link "$cc" $CPPFLAGS -O2 -DHAVE_CONFIG_H -I"$B/src" -I"$S/src" -fopenmp "$S/tests/dsd/$src" libsox_ng.la $extra $LDFLAGS -lm -lpthread $wraps -o "$E/$name" > "$E/$name.build.log" 2>&1
  ldd "$E/$name" > "$E/$name.ldd"
  "$E/$name" "$@" > "$E/$name.log" 2>&1
  echo PASS > "$E/$name.status"
}
case "$codec" in
flac)
 probe physical p49/flac_physical.c ""
 probe terminal p50/flac-terminal-physical.c "-Wl,--wrap=lsx_seeki,--wrap=FLAC__stream_encoder_delete,--wrap=FLAC__stream_decoder_delete,--wrap=FLAC__metadata_object_delete"
 probe admission p51/flac-admission-physical.c "-Wl,--wrap=FLAC__stream_encoder_delete,--wrap=FLAC__stream_decoder_delete,--wrap=FLAC__metadata_object_delete"
 probe read-terminal p52/flac-read-terminal.c "-Wl,--wrap=FLAC__stream_decoder_delete,--wrap=lsx_seeki"
 ;;
vorbis)
 probe terminal p55/vorbis-terminal.c "" "$E/normal.pcm"
 probe admission p68/codec-admission.c "-DP68_VORBIS"
 ;;
wavpack)
 probe terminal p55/wavpack-terminal.c "-Wl,--wrap=WavpackFlushSamples,--wrap=fseek"
 probe admission p68/codec-admission.c "-DP68_WAVPACK"
 ;;
*) exit 2;;
esac
