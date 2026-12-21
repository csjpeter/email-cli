#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Peter Csaszar (Császár Péter)
# Created: 2026-12-15
# EMAIL-350: gate 1 replays the seeds and the stored crash inputs of every fuzz target (tests/fuzz/) without the fuzzer, under ASan+UBSan, and checks tests/security/surface.conf.
set -u
cd "$(dirname "$(readlink -f "$0")")/../.." || exit 1
ROOT="$PWD"
OUT="$ROOT/build/fuzz-replay"
PASSED=0; FAILED=0
ok()  { echo "  [PASS] $1"; PASSED=$((PASSED + 1)); }
bad() { echo "  [FAIL] $1"; FAILED=$((FAILED + 1)); }

# surface.conf: no listener, only the fuzz time
conf=tests/security/surface.conf
if [ -f "$conf" ] && grep -qE '^fuzz-seconds [1-9][0-9]*$' "$conf"; then ok "1.1 surface.conf declares fuzz-seconds"; else bad "1.1 surface.conf lacks fuzz-seconds"; fi
kinds=$(grep -vE '^[[:space:]]*(#|$)' "$conf" | awk '{print $1}' | sort -u | tr '\n' ' ')
[ "$kinds" = "fuzz-seconds " ] && ok "1.2 the package opens no listener (only fuzz-seconds)" || bad "1.2 unexpected statements: $kinds"

mkdir -p "$OUT" || exit 1
if FUZZ_CFLAGS="-fsanitize=address,undefined -fno-sanitize-recover=undefined" tests/fuzz/build "$OUT"; then
    ok "2.1 the fuzz targets build"
else
    bad "2.1 the fuzz targets do not build"; echo "Passed: $PASSED Failed: $FAILED"; exit 1
fi

for d in tests/fuzz/seeds/*/; do
    t=$(basename "$d")
    [ -x "$OUT/$t" ] && ok "3.$t has a built target" || bad "3.$t seeds without a target"
    n=0
    for f in "$d"* "tests/fuzz/crashes/$t/"*; do
        [ -f "$f" ] || continue
        case "$f" in */.gitkeep) continue ;; esac
        n=$((n + 1))
        if log=$(timeout 300 "$OUT/$t" "$f" 2>&1); then ok "4.$t replays $(basename "$f")"; else bad "4.$t crashed on $f: $log"; fi
    done
    [ "$n" -gt 0 ] || bad "4.$t has no seed"
done

# every fuzz source has seeds
for s in tests/fuzz/fuzz_*.c; do
    t=$(basename "$s" .c)
    [ -d "tests/fuzz/seeds/$t" ] && ok "5.$t has a seed directory" || bad "5.$t has no seed directory"
done

echo "Passed: $PASSED Failed: $FAILED"
[ "$FAILED" -eq 0 ]
