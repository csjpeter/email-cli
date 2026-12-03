#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Peter Csaszar (Császár Péter)
# Created: 2026-12-02
# Static check: no new sleep or settle time in the test code (EMAIL-326).

# tests/wait-allow.txt holds, per file and function, the number of duration
# waits left outside the wait helpers, each line with its reason
# (policies/testing-model.md, "Wait for a condition, not for a clock").  More is
# a new sleep; fewer means the list is lowered with the change.  "--print [DIR]"
# prints the current counts, without reasons.
set -u
cd "$(dirname "$(readlink -f "$0")")/../.." || exit 1
PASSED=0; FAILED=0
ok()  { echo "  [PASS] $1"; PASSED=$((PASSED + 1)); }
bad() { echo "  [FAIL] $1"; FAILED=$((FAILED + 1)); }

count_waits() {  # count_waits ROOT: "FILE FUNCTION COUNT" for every wait
    ( cd "$1" && find tests -type f \( -name '*.c' -o -name '*.h' -o -name '*.sh' \) \
            ! -path tests/common/test_scratch.c ! -path tests/common/wait.sh \
            ! -name run_wait_audit.sh | LC_ALL=C sort | while IFS= read -r f; do
        awk -v file="$f" '
            BEGIN { sh = file ~ /\.sh$/; fn = "-" }
            sh && /^[A-Za-z_][A-Za-z0-9_]*[ \t]*\(\)/ { fn = $0; sub(/[ \t]*\(.*/, "", fn) }
            !sh && /^(static[ \t]+)?(inline[ \t]+)?(const[ \t]+)?[A-Za-z_][A-Za-z0-9_]*[ \t*]+[A-Za-z_][A-Za-z0-9_]*[ \t]*\(/ {
                fn = $0; sub(/[ \t]*\(.*/, "", fn); sub(/.*[ \t*]/, "", fn) }
            /^#define[ \t]/ { fn = $2; sub(/\(.*/, "", fn) }
            /^[ \t]*(\/\*|\*|\/\/|#)/ && !/^#define/ { next }
            /(pty_settle|usleep|nanosleep|(^|[^_a-z])sleep) *\(|(^|[;&|][ \t]*|[ \t])sleep +["$0-9.]/ { n[fn]++ }
            END { for (k in n) print file, k, n[k] }' "$f"
    done | LC_ALL=C sort )
}

allowed() {  # allowed LIST: the counts of the allow-list, without the reasons
    awk '!/^#/ { print $1, $2, $3 }' "$1" | LC_ALL=C sort
}

unexplained() {  # unexplained LIST: the lines that give no reason
    awk '!/^#/ && NF < 4' "$1"
}

if [ "${1:-}" = --print ]; then count_waits "${2:-.}"; exit; fi

WORK="build/wait-audit-test-$$"
mkdir -p "$WORK/tests" || exit 1
printf 'static void f(void) {\n    sleep(1);\n    pty_settle(s, 5);\n    /* sleep(2) */\n}\nint g(void) {\n    usleep(1);\n}\n' > "$WORK/tests/a.c"
printf 'sleep 1\n# sleep 2\nh() {\n x; sleep "$n"\n}\n' > "$WORK/tests/b.sh"
got=$(count_waits "$WORK")
want=$(printf 'tests/a.c f 2\ntests/a.c g 1\ntests/b.sh - 1\ntests/b.sh h 1')
[ "$got" = "$want" ] && ok "the check counts sleeps and settles per function, not comments" || bad "count: $got"
printf '# head\ntests/a.c f 2 a reason\ntests/a.c g 1\n' > "$WORK/list"
[ "$(unexplained "$WORK/list")" = "tests/a.c g 1" ] && ok "a line without a reason is found" || bad "reason check"
rm -f -- "$WORK/tests/a.c" "$WORK/tests/b.sh" "$WORK/list"
rmdir "$WORK/tests" "$WORK"

if diff <(allowed tests/wait-allow.txt) <(count_waits .); then
    ok "no duration wait beyond tests/wait-allow.txt"
else
    bad "duration waits differ from tests/wait-allow.txt (< allowed, > found): wait for an event; a removed wait lowers the list"
fi
none=$(unexplained tests/wait-allow.txt)
[ -z "$none" ] && ok "every allowed wait has its reason" || bad "no reason: $none"
echo "Passed: $PASSED / $((PASSED + FAILED))"
[ "$FAILED" -eq 0 ]
