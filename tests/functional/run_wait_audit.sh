#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Peter Csaszar (Császár Péter)
# Created: 2026-12-02
# Static check: no new sleep or settle time in the test code (EMAIL-326).

# tests/wait-allow.txt holds, per file, the number of duration waits it still
# has outside the wait helpers (policies/testing-model.md, "Wait for a
# condition, not for a clock").  More is a new sleep; fewer means the list is
# lowered with the change.  "--print [DIR]" prints the current list.
set -u
cd "$(dirname "$(readlink -f "$0")")/../.." || exit 1
PASSED=0; FAILED=0
ok()  { echo "  [PASS] $1"; PASSED=$((PASSED + 1)); }
bad() { echo "  [FAIL] $1"; FAILED=$((FAILED + 1)); }

count_waits() {  # count_waits ROOT: "FILE COUNT" for every file with a wait
    ( cd "$1" && find tests -type f \( -name '*.c' -o -name '*.h' -o -name '*.sh' \) \
            ! -path tests/common/test_scratch.c ! -path tests/common/wait.sh \
            ! -name run_wait_audit.sh | LC_ALL=C sort | while IFS= read -r f; do
        n=$(grep -v -E '^[[:space:]]*(/\*|\*|//|#)' "$f" \
            | grep -c -E '(pty_settle|usleep|nanosleep|(^|[^_a-z])sleep) *\(|(^|[;&|][[:space:]]*|[[:space:]])sleep +["$0-9.]')
        [ "$n" -eq 0 ] || echo "$f $n"
    done )
}

if [ "${1:-}" = --print ]; then count_waits "${2:-.}"; exit; fi

WORK="build/wait-audit-test-$$"
mkdir -p "$WORK/tests" || exit 1
printf 'void f(void) {\n    sleep(1);\n    pty_settle(s, 5);\n    /* sleep(2) */\n}\n' > "$WORK/tests/a.c"
printf 'sleep 1\n# sleep 2\nx; sleep "$n"\n' > "$WORK/tests/b.sh"
got=$(count_waits "$WORK")
[ "$got" = "$(printf 'tests/a.c 2\ntests/b.sh 2')" ] && ok "the check counts sleeps and settles, not comments" || bad "count: $got"
rm -f -- "$WORK/tests/a.c" "$WORK/tests/b.sh"
rmdir "$WORK/tests" "$WORK"

if diff <(grep -v '^#' tests/wait-allow.txt) <(count_waits .); then
    ok "no duration wait beyond tests/wait-allow.txt"
else
    bad "duration waits differ from tests/wait-allow.txt (< allowed, > found): wait for an event; a removed wait lowers the list"
fi
echo "Passed: $PASSED / $((PASSED + FAILED))"
[ "$FAILED" -eq 0 ]
