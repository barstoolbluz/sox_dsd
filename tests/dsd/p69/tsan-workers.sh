#!/bin/bash
# B must be an actual configured, fully TSan-instrumented GCC static build
# with --disable-openmp. No uninstrumented compact objects or OpenMP runtime.
set -euo pipefail
S=$(realpath "$1"); B=$(realpath "$2"); E=$(realpath -m "$3"); mode=$4
case "$mode" in fixture|real-topology) ;; *) exit 2;; esac
mkdir -p "$E"
cd "$B/src"
printf 'print-sox-ldadd:\n\t@echo $(sox_LDADD)\n' > "$E/ldadd.mk"
extra=$(make -s --no-print-directory -o Makefile -f Makefile -f "$E/ldadd.mk" print-sox-ldadd)
extra=${extra/libsox_ng.la/}
bash "$B/libtool" --mode=link gcc ${CPPFLAGS:-} -O1 -g -fsanitize=thread -DHAVE_CONFIG_H -I"$B/src" -I"$S/src" "$S/tests/dsd/p69/tsan-workers.c" libsox_ng.la $extra ${LDFLAGS:-} -Wl,--wrap=fopen -lm -lpthread -o "$E/tsan-workers" > "$E/link.log" 2>&1
ldd "$E/tsan-workers" > "$E/ldd.txt"
grep -q libtsan "$E/ldd.txt"
! grep -Eq 'libgomp|libomp' "$E/ldd.txt"
rc=0
for route in sdm7 sdm12; do
    status=0
    env -u SOX_DSD_SDM7_BACKEND TSAN_OPTIONS=halt_on_error=1:exitcode=66 "$E/tsan-workers" "$route" "$mode" > "$E/$route.log" 2>&1 || status=$?
    printf '%s\n' "$status" > "$E/$route.exit"
    if [ "$status" -ne 0 ] || ! grep -q '^PASS worker route$' "$E/$route.log"; then rc=1; fi
done
exit "$rc"
