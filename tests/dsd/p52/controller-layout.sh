#!/bin/bash
# Read allocation sizes from compile-only objects: execute no controller,
# worker, ISA-tier binary or owner stage. Full x86 feature-build superset.
set -euo pipefail
S=$(cd "$(dirname "$0")/../../../src" && pwd)
B=$(cd "${1:?config header directory}" && pwd)
O=$(mktemp -d)
trap 'rm -rf "$O"' EXIT
measure(){
 local name=$1 source=$2 type=$3; shift 3
 printf '#include "%s"\nunsigned char size_probe[sizeof(%s)];\n' "$source" "$type" > "$O/$name.c"
 "${CC:-gcc}" -DHAVE_CONFIG_H -I"$B" -I"$S" -I"$S/sdm7/common" -D_GNU_SOURCE -O0 -fopenmp-simd -pthread "$@" -c "$O/$name.c" -o "$O/$name.o"
 nm -S --radix=d "$O/$name.o" | awk '$4=="size_probe"{print 0+$2; found=1}END{if(!found)exit 1}'
}
c=$(measure controller pcmdsd.c 'struct lsx_pcmdsd')
s7=$(measure sdm7 dsd_sdm7.c 'struct lsx_sdm7_stream' -DSDM7_X86 -DSDM7_X86_WORKERS)
s12=$(measure sdm12 dsd_sdm12.c 'struct lsx_sdm12_stream' -DBEAM12_X86_BACKENDS -I"$S/sdm12/predictive")
w=$(measure weighted sdm7/weighted.c r9_pool -I"$S/sdm7/weighted")
s=$(measure stagger sdm7/stagger.c r9_pool -I"$S/sdm7/stagger")
a=$(measure avx2 sdm7/avx2_fast.c avx2_pool -I"$S/sdm7/avx2_fast" -DSDM7_AVX2_WORKERS -mavx2 -mfma -mbmi2 -mpopcnt)
pool=$w; ((s<=pool)) || pool=$s; ((a<=pool)) || pool=$a
mod=$((s7+pool)); ((s12<=mod)) || mod=$s12
# Max ring taps in admitted profiles 117; allocate 2*taps doubles.
# Both planar and bit buffers are allocated, one packed view can reuse bits.
# Two transcode PCM FIFO buffers, up to 256*64 doubles each.
# Gain list is separately 8*gain_count; fixed parent objects are excluded.
fixed=$((64*(c+2*117*8+mod+256*8+512*4)+2*256*64*8))
printf 'controller=%s sdm7=%s sdm12=%s weighted=%s stagger=%s avx2=%s\n' "$c" "$s7" "$s12" "$w" "$s" "$a"
printf 'fixed_requested_heap=%s gain_bytes=8*n maximum_sdm7_persistent_workers=192\n' "$fixed"
