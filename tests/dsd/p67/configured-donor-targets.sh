#!/bin/sh
# Link the actual configured native qualification targets, not a compact overlay.
set -eu
B=$(realpath "$1")
make -C "$B/test" dsd_test_sdm7_native dsd_test_sdm12_native
test -x "$B/test/dsd_test_sdm7_native"
test -x "$B/test/dsd_test_sdm12_native"
