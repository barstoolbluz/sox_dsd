#!/bin/sh
# Run only in a disposable, configured static GCC/x86-64 build. Keep all
# other objects and flags intact; undefine the SSE2 feature macro only for sdm.
set -eu
b=$(cd "${1:?configured disposable build}" && pwd)
source=$(cd "$(dirname "$0")/../.." && pwd)
flags=$(sed -n 's/^CFLAGS = //p' "$b/src/Makefile" | head -1)
test -n "$flags"
rm -f "$b/src/libsox_ng_la-sdm.lo"
make -C "$b/src" libsox_ng_la-sdm.lo CFLAGS="$flags -U__SSE2__"
make -C "$b/src" sox
python3 "$source/tests/dsd/test_legacy_sdm_guard_policy.py" --sox "$b/src/sox" --evidence "${2:?result JSON}"
