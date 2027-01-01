#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Peter Csaszar (Császár Péter)
# Created: 2026-12-10
# Tests the code quality steps of manage.sh with the devboard's own tool.

# EMAIL-342: `manage.sh static` fails on a new site and on a hand-added line of
# the allow file; `static --gate2` fails when the list grew.  The real tool
# (devboard-cli code-quality) on a scratch git tree under build/, which stays
# there until `manage.sh clean`.
set -u
cd "$(dirname "$(readlink -f "$0")")/../.." || exit 1
ROOT="$PWD"
WORK="$ROOT/build/code-quality-test-$$"
PASSED=0; FAILED=0
ok()  { echo "  [PASS] $1"; PASSED=$((PASSED + 1)); }
bad() { echo "  [FAIL] $1"; FAILED=$((FAILED + 1)); }

T="$WORK/tree"
mkdir -p "$T/src" || exit 1
cp "$ROOT/manage.sh" "$T/manage.sh" || exit 1
printf 'build/\n' > "$T/.gitignore"
cat > "$T/src/a.c" <<'SRC'
static int old(int a, int b, int c, int d, int e) { return a + b + c + d + e; }
int main(void) { return old(0, 0, 0, 0, 0); }
SRC
commit() {
    git -C "$T" add -A && git -C "$T" -c user.name=t -c user.email=t@example.org commit -q -m "$1"
}
git -C "$T" init -q && commit base || exit 1
TMPDIR="$WORK" devboard-cli code-quality --init-allow "$T" || { bad "0 the tool made no allow file"; exit 1; }
commit allow || exit 1
BASE=$(git -C "$T" rev-parse HEAD)
run() {  # run ARGS...: the code quality check of manage.sh in the scratch tree
    out=$(cd "$T" && MANAGE_CHECK_BASE="$BASE" ./manage.sh code-quality "$@" 2>&1); rc=$?
}

run
[ "$rc" -eq 0 ] && ok "1.1 the listed sites pass" || bad "1.1 (rc=$rc: $out)"

cp "$T/src/a.c" "$WORK/a.c.orig" || exit 1
printf 'int added(int a, int b, int c, int d, int e);\nint added(int a, int b, int c, int d, int e) { return old(a, b, c, d, e); }\n' >> "$T/src/a.c"
run
[ "$rc" -ne 0 ] && echo "$out" | grep -q '^  \[FAIL\] src/a.c:.*\[params\].*added' \
    && ok "2.1 a new site past a check fails and is named" || bad "2.1 (rc=$rc: $out)"

cp "$T/code-quality.allow" "$WORK/allow.orig" || exit 1
printf 'params\tsrc/a.c\tadded\t5\tby hand\nunused\tsrc/a.c\tadded\t1\tby hand\n' >> "$T/code-quality.allow"
run
[ "$rc" -ne 0 ] && echo "$out" | grep -q '\[FAIL\] code-quality.allow: a new line.*params src/a.c added' \
    && ok "2.2 a hand-added line of the allow file fails" || bad "2.2 (rc=$rc: $out)"

commit grown || exit 1
out=$(cd "$T" && MANAGE_QA2_SINCE="$BASE" ./manage.sh static --gate2 2>&1); rc=$?
[ "$rc" -ne 0 ] && echo "$out" | grep -q 'grew from 1 to 3' \
    && ok "3.1 gate 2 fails when the list grew" || bad "3.1 (rc=$rc: $out)"

cp "$WORK/a.c.orig" "$T/src/a.c" && cp "$WORK/allow.orig" "$T/code-quality.allow" && commit back || exit 1
out=$(cd "$T" && MANAGE_QA2_SINCE="$BASE" ./manage.sh static --gate2 2>&1); rc=$?
[ "$rc" -eq 0 ] && [ "$(cat "$T/build/code-quality-gate2.commit")" = "$(git -C "$T" rev-parse HEAD)" ] \
    && ok "3.2 a green gate 2 keeps its commit" || bad "3.2 (rc=$rc: $out)"
printf 'params\tsrc/a.c\tadded\t5\tby hand\n' >> "$T/code-quality.allow"
run --gate2
[ "$rc" -ne 0 ] && echo "$out" | grep -q 'grew from 1 to 2' \
    && ok "3.3 the next gate 2 compares with the kept commit" || bad "3.3 (rc=$rc: $out)"

run --full
[ "$rc" -eq 0 ] && echo "$out" | grep -q '^# sites=1 listed=2$' \
    && ok "4.1 --full lists the sites and gives no verdict" || bad "4.1 (rc=$rc: $out)"
run --bogus
[ "$rc" -eq 2 ] && ok "4.2 an unknown option is a usage error" || bad "4.2 (rc=$rc: $out)"

"$ROOT/manage.sh" help | grep -q '^  static ' && ok "5.1 help lists static" || bad "5.1 help lacks static"
awk '/^    check\)/,/;;/' "$ROOT/manage.sh" | grep -Eq 'run_gates check .*(static|code-quality|headers|names|declared)' \
    && bad "5.2 check runs a static check" || ok "5.2 check runs no static check"
awk '/^    static\)/,/;;/' "$ROOT/manage.sh" | grep -q 'run_gates static code-quality headers names declared' \
    && ok "5.3 static runs every static check" || bad "5.3 static lacks a check"

echo "Passed: $PASSED / $((PASSED + FAILED))"
[ "$FAILED" -eq 0 ]
