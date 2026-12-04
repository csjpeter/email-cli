#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Peter Csaszar (Császár Péter)
# Created: 2026-12-04
# Tests that `manage.sh coverage` leaves the counters of each kind from one run.

# EMAIL-330.  Part 1 runs a copy of manage.sh in a scratch tree under build/ with
# stub cmake, lcov and suites: every suite runs exactly once, each kind writes
# into its own directory, no threshold fails the verb, a failing suite does.
# Part 2 runs coverage_capture.sh on a small program built with gcc: each kind's
# tracefile holds its own lines, external and all are unions.
set -u
cd "$(dirname "$(readlink -f "$0")")/../.." || exit 1
ROOT="$PWD"
WORK="$ROOT/build/coverage-test-$$"
PASSED=0; FAILED=0
ok()  { echo "  [PASS] $1"; PASSED=$((PASSED + 1)); }
bad() { echo "  [FAIL] $1"; FAILED=$((FAILED + 1)); }

T="$WORK/tree"
mkdir -p "$WORK/stubs" "$T/build/tests/unit/bin" "$T/build/tests/functional/bin" \
         "$T/build/tests/pty/bin" "$T/tests/integration" "$T/tests/functional" "$T/bin" || exit 1
cp "$ROOT/manage.sh" "$T/manage.sh" || exit 1
cp "$ROOT/tests/CMakeLists.txt" "$T/tests/CMakeLists.txt" || exit 1
cp "$ROOT/tests/functional/gcda_check.sh" "$ROOT/tests/functional/coverage_summary.sh" "$T/tests/functional/" || exit 1
# The capture is part 2's subject; here a stub writes the tracefiles it names.
cat > "$T/tests/functional/coverage_capture.sh" <<'STUB'
#!/bin/sh
build=$2; shift 2
for k in "$@" external; do printf 'LF:10\nLH:1\n' > "$build/coverage-$k.info"; done
printf 'LF:10\nLH:1\n' > "$build/coverage.info"
STUB
cat > "$WORK/stubs/cmake" <<'STUB'
#!/bin/sh
d=$(pwd)
case "$d" in */build) ;; *) d="$d/build" ;; esac
mkdir -p "$d"
for b in email-cli email-cli-ro email-sync email-tui email-import-rules; do : > "$d/$b"; done
STUB
# a figure far below every threshold
cat > "$WORK/stubs/lcov" <<'STUB'
#!/bin/sh
echo "  lines......: 10.0% (1 of 10 lines)"
STUB
printf '#!/bin/sh\nexit 0\n' > "$WORK/stubs/genhtml"
# A suite: notes its name and counter directory, writes a counter there.
cat > "$WORK/suite" <<STUB
#!/bin/sh
name=\$(basename "\$0" .sh)
echo "\$name \${GCOV_PREFIX:-none}" >> "$WORK/ran.txt"
[ -z "\${GCOV_PREFIX:-}" ] || printf 'adcg' > "\$GCOV_PREFIX/\$name.gcda"
echo "Passed: 1 / 1"
[ "\${STUB_FAIL:-}" != "\$name" ]
STUB
chmod 755 "$WORK/suite" "$WORK/stubs/"* "$T/tests/functional/coverage_capture.sh"
install_suite() { cp "$WORK/suite" "$1" && chmod 755 "$1" || exit 1; }
install_suite "$T/build/tests/unit/bin/test-runner"
install_suite "$T/build/tests/functional/bin/run_functional"
install_suite "$T/tests/integration/run_integration.sh"
install_suite "$T/tests/integration/run_local_dovecot.sh"
LABELS=$(sed -n 's/^project_test(pty test-pty-\([a-z-]*\) .*/\1/p' tests/CMakeLists.txt)
for l in $LABELS; do install_suite "$T/build/tests/pty/bin/test-pty-$l"; done

run() {
    : > "$WORK/ran.txt"
    out=$(cd "$T" && WORKSPACE_LIBS=system PATH="$WORK/stubs:$PATH" ./manage.sh coverage 2>&1); rc=$?
}

run
[ "$rc" -eq 0 ] && ok "1.1 low figures do not fail coverage" || bad "1.1 rc=$rc: $out"
total=$(wc -l < "$WORK/ran.txt"); distinct=$(awk '{print $1}' "$WORK/ran.txt" | sort -u | wc -l)
want=$(($(echo "$LABELS" | wc -w) + 4))
[ "$total" -eq "$want" ] && [ "$distinct" -eq "$want" ] \
    && ok "1.2 every suite ran exactly once ($want)" || bad "1.2 $total runs of $distinct suites, want $want: $(cat "$WORK/ran.txt")"
C="$T/build/coverage"
for pair in unit:test-runner functional:run_functional integration:run_integration integration:run_local_dovecot pty:test-pty-views; do
    k=${pair%%:*}; n=${pair#*:}
    [ -f "$C/$k/$n.gcda" ] && ok "1.3 $n wrote into $k" || bad "1.3 no $C/$k/$n.gcda"
done
[ "$(find "$C" -name '*.gcda' | wc -l)" -eq "$want" ] && [ "$(find "$C/unit" -name '*.gcda' | wc -l)" -eq 1 ] \
    && ok "1.4 no counter is shared between kinds or lost" || bad "1.4 $(find "$C" -name '*.gcda')"
scopes=$(sed -n 's/^scope: \([a-z]*\) build\/coverage\/\1 1 10$/\1/p' "$T/build/result/coverage.result" | tr '\n' ' ')
[ "$scopes" = "unit functional pty integration " ] && ok "1.5 one scope line per kind" || bad "1.5 $(cat "$T/build/result/coverage.result")"
sed -n 's/^suite: //p' "$T/build/result/coverage.result" | grep -q '^unit/unit pass ' \
    && ok "1.6 suites are named kind/name" || bad "1.6 $(cat "$T/build/result/coverage.result")"
STUB_FAIL=run_functional run
[ "$rc" -ne 0 ] && echo "$out" | grep -q "a suite failed" && [ "$(wc -l < "$WORK/ran.txt")" -eq "$want" ] \
    && ok "1.7 a failing suite fails coverage after all ran" || bad "1.7 rc=$rc: $out"
grep -Eq 'COVERAGE_(MIN|TARGET)' "$ROOT/manage.sh" && bad "1.8 manage.sh holds a threshold" || ok "1.8 no threshold in manage.sh"

# 2. the real capture: three functions, one run by unit, one by pty, one by none.
P="$WORK/prog"
mkdir -p "$P/src" "$P/build/obj" || exit 1
cat > "$P/src/p.c" <<'SRC'
int a(void) { return 1; }
int b(void) { return 2; }
int c(void) { return 3; }
int main(int n, char **v) {
    (void)v;
    if (n == 1) return a() - 1;
    return b() - 2;
}
SRC
gcc --coverage -c "$P/src/p.c" -o "$P/build/obj/p.o" && gcc --coverage "$P/build/obj/p.o" -o "$P/build/p" || { bad "2.0 build"; exit 1; }
mkdir -p "$P/build/coverage/unit" "$P/build/coverage/pty/_stray/build/obj" || exit 1
GCOV_PREFIX="$P/build/coverage/unit" "$P/build/p" || bad "2.0 unit run"
"$P/build/p" x || bad "2.0 pty run"      # writes beside the object: a stray
mv "$P/build/obj/p.gcda" "$P/build/coverage/pty/_stray/build/obj/p.gcda" || bad "2.0 stray"
out=$("$ROOT/tests/functional/coverage_capture.sh" "$P" "$P/build" unit pty 2>&1); rc=$?
[ "$rc" -eq 0 ] && ok "2.1 the capture succeeds" || bad "2.1 rc=$rc: $out"
hit() { awk -F'[:,]' -v l="$2" '$1 == "DA" && $2 == l { print ($3 > 0 ? "y" : "n") }' "$P/build/$1"; }
lines() { echo "$(hit "$1" 1)$(hit "$1" 2)$(hit "$1" 3)"; }
[ "$(lines coverage-unit.info)" = ynn ] && ok "2.2 unit holds only its own lines" || bad "2.2 $(lines coverage-unit.info)"
[ "$(lines coverage-pty.info)" = nyn ] && ok "2.3 pty holds only its own lines" || bad "2.3 $(lines coverage-pty.info)"
[ "$(lines coverage-external.info)" = nyn ] && ok "2.4 external leaves unit out" || bad "2.4 $(lines coverage-external.info)"
[ "$(lines coverage.info)" = yyn ] && ok "2.5 all is the union" || bad "2.5 $(lines coverage.info)"

# The scratch stays under build/, but its notes and counters must not: a later
# coverage run of the tree would read them as its own.
find "$ROOT/build/coverage-test-$$" -type f \( -name '*.gcno' -o -name '*.gcda' \) -delete
echo "Passed: $PASSED / $((PASSED + FAILED))"
[ "$FAILED" -eq 0 ]
