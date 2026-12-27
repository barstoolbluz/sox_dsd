#!/bin/bash
# Fresh controller translation units, explicit Makefile.am flags, compact link.
# Not an Autotools configured or pinned build.
set -euxo pipefail
S=$(realpath "$1"); B=$(realpath "$2"); O=$3; mkdir "$O"; O=$(realpath "$O")
cd "$S"
C=(-DHAVE_CONFIG_H -I"$B" -Isrc -Isrc/sdm12/predictive -Isrc/sdm12/r7 -std=c11 -O3 -fvisibility=hidden -fno-lto -fno-fast-math -fno-associative-math -ffp-contract=off -fexcess-precision=standard -march=x86-64 -mtune=generic)
D=(-mfma -mavx512f -mavx512dq -mavx512vl -mpopcnt)
s7() { local src=$1 out=$2; shift 2; gcc "${C[@]}" -D_GNU_SOURCE -fopenmp-simd -Isrc/sdm7/common "$@" -c "$src" -o "$O/$out.o"; }
s7 src/dsd_sdm7.c dsd_sdm7 -DSDM7_X86 -DSDM7_X86_WORKERS
s7 src/sdm7/portable.c portable
s7 src/sdm7/avx.c avx -Isrc/sdm7/avx -mavx -mssse3 -mpopcnt
s7 src/sdm7/avx2_fast.c avx2 -Isrc/sdm7/avx2_fast -mavx2 -mfma -mbmi2 -mpopcnt -pthread -DSDM7_AVX2_WORKERS
s7 src/sdm7/serial.c serial -Isrc/sdm7/serial
s7 src/sdm7/weighted.c weighted -Isrc/sdm7/weighted -pthread
s7 src/sdm7/stagger.c stagger -Isrc/sdm7/stagger -pthread
s12() { local src=$1 out=$2; shift 2; gcc "${C[@]}" "$@" -c "$src" -o "$O/$out.o"; }
s12 src/dsd_sdm12.c dsd_sdm12 -DBEAM12_X86_BACKENDS
s12 src/sdm12/r16/dispatch.c dispatch -DBEAM12_X86_BACKENDS
s12 src/sdm12/predictive/beam12.c scalar -Dbeam12_process=beam12_scalar_process
tier() { local src=$1 name=$2; shift 2; s12 "$src" "$name" "-Dbeam12_init=beam12_${name}_init" "-Dbeam12_validate=beam12_${name}_validate" "-Dbeam12_process=beam12_${name}_process" "$@"; }
s12 src/sdm12/r2/beam12_partial.c avx2_12 -Dbeam12_init=beam12_avx2_init -Dbeam12_validate=beam12_avx2_validate -Dbeam12_process=beam12_avx2_process -mavx2 -mno-fma
tier src/sdm12/r3/beam12_optimized.c avx512 -mavx512f -mavx512dq -mavx512vl -mprefer-vector-width=256 -mno-fma
tier src/sdm12/r4/beam12_triangular.c triangular "${D[@]}"
tier src/sdm12/r5/beam12_rank9.c rank9 "${D[@]}"
tier src/sdm12/r6/beam12_rank6.c rank6 "${D[@]}"
tier src/sdm12/r7/beam12_rank4.c rank4 "${D[@]}"
tier src/sdm12/r8/beam12_fma.c fma "${D[@]}"
s12 src/sdm12/r16/beam12_plan.c plan -Dbeam12_init=beam12_plan_init -Dbeam12_validate=beam12_plan_validate -DR16_FULL "${D[@]}" -pthread
s12 src/sdm12/r16/beam12_gather.c gather -Dbeam12_init=beam12_r9_gather_init -Dbeam12_validate=beam12_r9_gather_validate -Dbeam12_process=beam12_r9_gather_process -DR16_FULL "${D[@]}"
gcc -DHAVE_CONFIG_H -I"$B" -Isrc -O2 -ffp-contract=off -fno-fast-math -fno-lto -fopenmp -c src/libsox_i.c -o "$O/libsox_i.o"
# Both fresh adapter sets use the same local support archive.
for n in 7 12; do gcc "${C[@]}" "tests/dsd/test_sdm${n}_native.c" "$O/"*.o "$B/exp10.o" "$B/libsox_ng.a" -Wl,-l:libFLAC.so.14 -Wl,-l:libpng16.so.16 -lz -lm -lpthread -fopenmp -o "$O/unit$n"; done
sha256sum "$O/"*.o "$O"/unit*
