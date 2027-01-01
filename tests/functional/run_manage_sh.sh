#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Peter Csaszar (Császár Péter)
# Created: 2026-10-10
# Tests that manage.sh reports honest verdicts.

# manage.sh keeps its promises about verdicts (EMAIL-32): a failed copy fails
# the build, `check` reports each gate and fails when one fails, and nothing in
# the script swallows an error.  Runs a copy of manage.sh in a scratch tree
# under build/ with a stub cmake first on PATH, so it needs no real build.
set -u
cd "$(dirname "$(readlink -f "$0")")/../.." || exit 1
ROOT="$PWD"
WORK="$ROOT/build/manage-sh-test-$$"
PASSED=0; FAILED=0
ok()  { echo "  [PASS] $1"; PASSED=$((PASSED + 1)); }
bad() { echo "  [FAIL] $1"; FAILED=$((FAILED + 1)); }

mkdir -p "$WORK/stubs" "$WORK/tree/build" || exit 1
cp "$ROOT/manage.sh" "$WORK/tree/manage.sh" || { bad "0.1 manage.sh copy"; exit 1; }
# The scratch tree is a repository of its own with no mainline: `check` then
# finds no base and runs every gate, whatever paths the checkout under test
# changed (a docs-only branch would make it skip the suites and show no FAIL).
git init -q "$WORK/tree" || { bad "0.2 git init"; exit 1; }
# A cmake that "succeeds" and builds nothing: the build directory stays empty.
printf '#!/bin/sh\nexit 0\n' > "$WORK/stubs/cmake"
chmod 755 "$WORK/stubs/cmake"

# 1. build: the binaries were not produced, so the copy must fail the build.
out=$(cd "$WORK/tree" && WORKSPACE_LIBS=system PATH="$WORK/stubs:$PATH" ./manage.sh build 2>&1); rc=$?
[ "$rc" -ne 0 ]                              && ok "1.1 build exits non-zero without binaries" || bad "1.1 build exited 0"
echo "$out" | grep -q "cannot stat"            && ok "1.2 the cp error is shown"               || bad "1.2 no cp error in: $(echo "$out" | tail -2)"
echo "$out" | grep -q "Build complete"         && bad "1.3 claims 'Build complete'"            || ok "1.3 does not claim 'Build complete'"
[ -n "$out" ]                                || bad "1.4 output is empty"

# 2. check: every gate is named, a failing gate is FAIL, the verb exits 1.
out=$(cd "$WORK/tree" && PATH="$WORK/stubs:$PATH" ./manage.sh check 2>&1); rc=$?
[ "$rc" -ne 0 ]                              && ok "2.1 check exits non-zero when gates fail"  || bad "2.1 check exited 0"
for g in test functional pty integration; do
    echo "$out" | grep -Eq "^  $g +FAIL$"    && ok "2.2 summary shows $g FAIL"               || bad "2.2 no '$g FAIL' line"
done
echo "$out" | grep -Eq "^  (test|functional|pty|integration) +PASS$" && bad "2.3 a failing gate is shown as PASS" || ok "2.3 no failing gate shown as PASS"
echo "$out" | grep -Eq "^  (headers|names|declared|static|code-quality) " && bad "2.4 check runs a static check" || ok "2.4 check runs no static check"
echo "$out" | grep -Eq "check: (valgrind|sanitize|coverage)" && bad "2.5 check starts a QA 2 gate" || ok "2.5 check never starts valgrind, sanitize or coverage"

# 3. the script itself suppresses nothing.
SUPPRESS=$(grep -c -E '2>/dev/null|\|\| true|set \+e' "$ROOT/manage.sh")
[ "$(wc -l < "$ROOT/manage.sh")" -gt 100 ]   && ok "3.1 manage.sh has content"               || bad "3.1 manage.sh is short"
[ "$SUPPRESS" -eq 0 ]                         && ok "3.2 no suppressed error output or verdict" || bad "3.2 $SUPPRESS suppressing line(s)"
"$ROOT/manage.sh" help | grep -q '^  check '  && ok "3.3 help lists check"                    || bad "3.3 help does not list check"

# 4. coverage: an invalid .gcda is named, removed and fails the check (EMAIL-119);
# valid ones are left alone; the coverage run gives the PTY children time to exit.
G="$WORK/gcda"
mkdir -p "$G/sub" || exit 1
: > "$G/sub/empty.c.gcda"
printf 'adcgvalid-looking' > "$G/sub/good.c.gcda"
printf 'xy' > "$G/sub/short.c.gcda"
out=$("$ROOT/tests/functional/gcda_check.sh" "$G" 2>&1); rc=$?
[ "$rc" -eq 1 ]                                   && ok "4.1 invalid .gcda files fail the check"    || bad "4.1 exit $rc"
echo "$out" | grep -q "empty.c.gcda"              && ok "4.2 the empty file is named"                || bad "4.2 no name in: $out"
echo "$out" | grep -q "short.c.gcda"              && ok "4.3 the truncated file is named"            || bad "4.3 no name in: $out"
echo "$out" | grep -q "good.c.gcda"               && bad "4.4 a valid file is reported"              || ok "4.4 the valid file is not reported"
[ ! -e "$G/sub/empty.c.gcda" ] && [ -e "$G/sub/good.c.gcda" ] && ok "4.5 bad files removed, good one kept" || bad "4.5 file state wrong"
out=$("$ROOT/tests/functional/gcda_check.sh" "$G" 2>&1); rc=$?
[ "$rc" -eq 0 ]                                   && ok "4.6 a clean tree passes"                    || bad "4.6 exit $rc: $out"
grep -q 'PTYTEST_CLOSE_GRACE_MS' "$ROOT/manage.sh" && ok "4.7 the coverage run sets the PTY close grace" || bad "4.7 grace not set"

# 5. coverage summary line (EMAIL-120): figures come from the tracefiles.
C="$WORK/cov"
mkdir -p "$C" || exit 1
printf 'SF:a.c\nFNF:4\nFNH:2\nLF:10\nLH:5\nend_of_record\n' > "$C/unit.info"
printf 'SF:a.c\nLF:10\nLH:8\nend_of_record\n' > "$C/func.info"
printf 'SF:a.c\nFNF:10\nFNH:9\nLF:20\nLH:19\nend_of_record\nSF:b.c\nFNF:10\nFNH:10\nLF:20\nLH:20\nend_of_record\n' > "$C/all.info"
out=$("$ROOT/tests/functional/coverage_summary.sh" 2026-10-17 abc123 "$C/unit.info" "$C/func.info" "$C/all.info" 2>&1); rc=$?
[ "$rc" -eq 0 ] && [ "$out" = "2026-10-17 abc123 unit=50.0% functional=80.0% combined=97.5% functions=95.0%" ] \
    && ok "5.1 the summary line is computed from the tracefiles" || bad "5.1 rc=$rc line: $out"
out=$("$ROOT/tests/functional/coverage_summary.sh" d c "$C/none.info" "$C/func.info" "$C/all.info" 2>&1); rc=$?
[ "$rc" -eq 1 ] && echo "$out" | grep -q "none.info" && ok "5.2 a missing tracefile is an error that names it" || bad "5.2 rc=$rc: $out"
grep -q 'coverage-summary.txt' "$ROOT/manage.sh" && ok "5.3 the coverage run records the line" || bad "5.3 not recorded"

# 6. test-base (EMAIL-389): no project has a test base any more; the verb is gone.
out=$("$ROOT/manage.sh" test-base 2>&1); rc=$?
[ "$rc" -eq 2 ] && ok "6.1 test-base is an unknown command and exits 2" || bad "6.1 rc=$rc: $out"
"$ROOT/manage.sh" help | grep -q 'test-base' && bad "6.2 help still lists test-base" || ok "6.2 help does not list test-base"
grep -q 'test_base' "$ROOT/manage.sh" && bad "6.3 manage.sh still has test_base" || ok "6.3 manage.sh has no test_base"

# 7. QA levels (EMAIL-286): check is QA 1 and skips its suites when only
# non-code paths changed; check-deep is QA 2.  A scratch git repository, a stub
# cmake that builds nothing: the gates fail, their names are what is read.
G7="$WORK/qa"
mkdir -p "$G7/docs" "$G7/tests/unit" "$WORK/stubs7" || exit 1
cp "$ROOT/manage.sh" "$G7/manage.sh" || exit 1
printf '#!/bin/sh\nexit 0\n' > "$WORK/stubs7/cmake"; chmod 755 "$WORK/stubs7/cmake"
printf 'doc\n' > "$G7/docs/a.txt"; printf 'int x;\n' > "$G7/tests/unit/t.c"
( cd "$G7" && git init -q . && git add . \
    && git -c user.name=t -c user.email=t@example.org commit -q -m base ) || { bad "7.0 scratch repository"; exit 1; }
BASE7=$(git -C "$G7" rev-parse HEAD)
qa() {  # qa <verb>: output in $out
    out=$(cd "$G7" && MANAGE_CHECK_BASE="$BASE7" WORKSPACE_LIBS=system PATH="$WORK/stubs7:$PATH" ./manage.sh "$@" 2>&1)
}
printf 'more\n' >> "$G7/docs/a.txt"; printf '# note\n' > "$G7/README.md"
qa check
echo "$out" | grep -q "^no code changed: suites skipped: test functional pty integration$" \
    && ok "7.1 a docs-only diff says which suites are skipped" || bad "7.1 no skip line in: $out"
echo "$out" | grep -Eq "^=== check: (test|functional|pty|integration) ===$" \
    && bad "7.2 a docs-only diff ran a suite" || ok "7.2 a docs-only diff runs no suite"
echo "$out" | grep -Eq "^=== check: (headers|names|declared|static|code-quality) ===$" && bad "7.3 a static check ran in check" || ok "7.3 check runs no static check"
printf 'int y;\n' >> "$G7/tests/unit/t.c"
qa check
echo "$out" | grep -q "no code changed" && bad "7.4 a test-file change was skipped" || ok "7.4 a test-file change is not skipped"
for g in test functional pty integration; do
    echo "$out" | grep -q "^=== check: $g ===$" && ok "7.5 $g runs on a code change" || bad "7.5 $g did not run"
done
echo "$out" | grep -q "Running unit tests with Valgrind" && bad "7.6 check started valgrind" || ok "7.6 check never starts valgrind"
qa check-deep
for g in valgrind sanitize coverage code-quality; do
    echo "$out" | grep -q "^=== check-deep: $g ===$" && ok "7.7 check-deep runs $g" || bad "7.7 check-deep did not run $g"
done
echo "$out" | grep -q "Running unit tests with Valgrind" && ok "7.8 check-deep starts valgrind" || bad "7.8 valgrind not started: $out"
[ -f "$G7/build/result/check-deep.result" ] && ok "7.9 check-deep keeps its result in build/result/" || bad "7.9 no check-deep.result"
"$ROOT/manage.sh" help | grep -q '^  check-deep ' && ok "7.10 help lists check-deep" || bad "7.10 help lacks check-deep"

# 8. step lines (EMAIL-293): "step N/M: NAME", M = the steps that really run.
git -C "$G7" checkout -q -- tests/unit/t.c && git -C "$G7" clean -fdq
printf 'more\n' >> "$G7/docs/a.txt"
qa check
[ "$(echo "$out" | grep -c '^step ')" -eq 0 ] \
    && ok "8.1 a skipped run has no step line" || bad "8.1 step lines: $(echo "$out" | grep '^step')"
echo "$out" | grep -Eq "^step [0-9]+/[0-9]+: (unit|component|pty|integration)$" \
    && bad "8.2 a skipped suite is announced" || ok "8.2 skipped suites have no step line"
printf 'int y;\n' >> "$G7/tests/unit/t.c"
qa check
for want in "1/4: unit" "2/4: component" "3/4: pty" "4/4: integration"; do
    echo "$out" | grep -q "^step $want$" && ok "8.3 step $want" || bad "8.3 no 'step $want'"
done
[ "$(echo "$out" | grep -c '^step ')" -eq 4 ] && ok "8.4 exactly four step lines" || bad "8.4 wrong count"
qa static
for g in code-quality headers names declared; do
    echo "$out" | grep -q "^=== static: $g ===$" && ok "8.6 static runs $g" || bad "8.6 static did not run $g"
done
echo "$out" | grep -Eq "^  (code-quality|headers|names|declared) +(PASS|FAIL)$" \
    && ok "8.7 static lists every check in its summary" || bad "8.7 no summary: $out"
qa check-deep
for want in "1/4: valgrind" "2/4: sanitizer" "3/4: coverage" "4/4: code-quality"; do
    echo "$out" | grep -q "^step $want$" && ok "8.5 step $want" || bad "8.5 no 'step $want'"
done

case "$WORK" in
    "$ROOT"/build/manage-sh-test-*) ;;
    *) echo "ERROR: refusing unsafe path '$WORK'" >&2; exit 1 ;;
esac
rm -rf "$ROOT/build/manage-sh-test-${WORK##*/manage-sh-test-}"
echo "Passed: $PASSED / $((PASSED + FAILED))"
[ "$FAILED" -eq 0 ]
