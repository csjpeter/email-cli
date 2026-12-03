#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Peter Csaszar (Császár Péter)
# Created: 2026-12-02
# Tests the test names of manage.sh and its failure list (EMAIL-326).
set -u
cd "$(dirname "$(readlink -f "$0")")/../.." || exit 1
PASSED=0; FAILED=0
ok()  { echo "  [PASS] $1"; PASSED=$((PASSED + 1)); }
bad() { echo "  [FAIL] $1"; FAILED=$((FAILED + 1)); }

for v in test functional pty integration; do
    out=$(MANAGE_TIMED=1 ./manage.sh "$v" --list); rc=$?
    [ "$rc" -eq 0 ] && [ -n "$out" ] && ok "$v --list exits 0 with names" || bad "$v --list (rc=$rc)"
    MANAGE_TIMED=1 ./manage.sh "$v" no_such_name_xyz; rc=$?
    [ "$rc" -eq 2 ] && ok "$v: an unknown name exits 2" || bad "$v unknown name (rc=$rc)"
done
MANAGE_TIMED=1 ./manage.sh test --list | grep -qx test_logger && ok "unit names are listed" || bad "no test_logger"
MANAGE_TIMED=1 ./manage.sh pty --list | grep -qx 'views:test_help_list' && ok "pty names are SUITE:TEST" || bad "no views:test_help_list"

MANAGE_TIMED=1 ./manage.sh test --list | grep -x 'test_run_test:test_rt_pass_fail_lines' >/dev/null &&
    ok "unit tests are listed as SUITE:TEST" || bad "no unit SUITE:TEST"
MANAGE_TIMED=1 ./manage.sh functional --list | grep -x 'run_functional:1' >/dev/null &&
    ok "functional phases are listed as SUITE:TEST" || bad "no functional SUITE:TEST"

# The failure list of a gate names the failed tests with the gate and the line.
# shellcheck disable=SC1090
source <(sed -n '/^failed_lines() {/,/^}/p' manage.sh)
log="build/names-test-$$.log"
mkdir -p build
printf 'x\n  [PASS] a\n  [FAIL] b\n  [FAILED] unit/c: fail (exit 1)\n' > "$log"
got=$(failed_lines pty "$log")
want=$(printf '  pty: [FAIL] b (log line 3)\n  pty: [FAILED] unit/c: fail (exit 1) (log line 4)')
[ "$got" = "$want" ] && ok "a red test is listed with gate and position" || bad "list: $got"
rm -f -- "$log"

echo "Passed: $PASSED / $((PASSED + FAILED))"
[ "$FAILED" -eq 0 ]
