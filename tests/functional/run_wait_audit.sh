#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Peter Csaszar (Császár Péter)
# Created: 2026-12-02
# Static check: no new sleep or settle time in the test code (EMAIL-326), no
# wait with a number at the call, no load scaling and no wait for a quiet
# machine (EMAIL-371).

# tests/wait-allow.txt holds, per file and function, the number of duration
# waits left outside the wait helpers, each line with its reason
# (policies/testing-model.md, "Wait for a condition, not for a clock").  Counted:
# sleeps, settle times, poll/select calls of the C tests (a counted or timed poll
# loop is one), and, as FUNCTION:steps, the '|' step marks in the key strings of
# the suites that type through tests/unit/pty_stdio.h.  More is a new wait; fewer
# means the list is lowered with the change.  "left for the next review" is not a
# reason.  "--print [DIR]" prints the current counts, without reasons.
set -u
cd "$(dirname "$(readlink -f "$0")")/../.." || exit 1
PASSED=0; FAILED=0
ok()  { echo "  [PASS] $1"; PASSED=$((PASSED + 1)); }
bad() { echo "  [FAIL] $1"; FAILED=$((FAILED + 1)); }

typed_files() {  # the suites that include pty_stdio.h and what they include
    local f inc dir
    grep -l '^#include "pty_stdio.h"' $(find tests -type f \( -name '*.c' -o -name '*.inc' \)) |
    while IFS= read -r f; do
        echo "$f"; dir=$(dirname "$f")
        sed -n 's/^#include "\([^"]*\.\(h\|inc\)\)".*/\1/p' "$f" | while IFS= read -r inc; do
            case "$inc" in pty_stdio.h|test_helpers.h) continue ;; esac
            if [ -f "$dir/$inc" ]; then echo "$dir/$inc"; fi
        done
    done
}

count_waits() {  # count_waits ROOT: "FILE FUNCTION COUNT" for every wait
    ( cd "$1" || exit 1
      typed=" $(typed_files | LC_ALL=C sort -u | tr '\n' ' ') "
      find tests -type f \( -name '*.c' -o -name '*.h' -o -name '*.inc' -o -name '*.sh' \) \
            ! -path tests/common/test_scratch.c ! -path tests/common/wait.sh \
            ! -name run_wait_audit.sh | LC_ALL=C sort | while IFS= read -r f; do
        keys=0; case "$typed" in *" $f "*) keys=1 ;; esac
        awk -v file="$f" -v keys="$keys" '
            BEGIN { sh = file ~ /\.sh$/; fn = "-" }
            sh && /^[A-Za-z_][A-Za-z0-9_]*[ \t]*\(\)/ { fn = $0; sub(/[ \t]*\(.*/, "", fn) }
            !sh && /^(static[ \t]+)?(inline[ \t]+)?(const[ \t]+)?[A-Za-z_][A-Za-z0-9_]*[ \t*]+[A-Za-z_][A-Za-z0-9_]*[ \t]*\(/ {
                fn = $0; sub(/[ \t]*\(.*/, "", fn); sub(/.*[ \t*]/, "", fn) }
            /^#define[ \t]/ { fn = $2; sub(/\(.*/, "", fn) }
            /^[ \t]*(\/\*|\*|\/\/|#)/ && !/^#define/ { next }
            /(pty_settle|usleep|nanosleep|(^|[^_a-z])sleep) *\(|(^|[;&|][ \t]*|[ \t])sleep +["$0-9.]/ { n[fn]++; next }
            !sh && /(^|[^_a-z>.])(poll|ppoll|select|epoll_wait) *\(/ { n[fn]++ }
            keys {
                rest = $0
                while (match(rest, /"([^"\\]|\\.)*"/)) {
                    str = substr(rest, RSTART, RLENGTH)
                    rest = substr(rest, RSTART + RLENGTH)
                    c = gsub(/\|/, "", str)
                    if (c) n[fn ":steps"] += c
                }
            }
            END { for (k in n) print file, k, n[k] }' "$f"
    done | LC_ALL=C sort )
}

allowed() {  # allowed LIST: the counts of the allow-list, without the reasons
    awk '!/^#/ { print $1, $2, $3 }' "$1" | LC_ALL=C sort
}

unexplained() {  # unexplained LIST: the lines that give no real reason
    awk '!/^#/ && (NF < 4 || /next review/)' "$1"
}

if [ "${1:-}" = --print ]; then count_waits "${2:-.}"; exit; fi

WORK="build/wait-audit-test-$$"
mkdir -p "$WORK/tests" || exit 1
printf 'static void f(void) {\n    sleep(1);\n    pty_settle(s, 5);\n    /* sleep(2) */\n}\nint g(void) {\n    usleep(1);\n}\n' > "$WORK/tests/a.c"
printf 'sleep 1\n# sleep 2\nh() {\n x; sleep "$n"\n}\n' > "$WORK/tests/b.sh"
printf 'static void p(void) {\n    while (poll(&pf, 1, 200) == 0) { }\n    select(1, 0, 0, 0, &tv);\n    imap_select(c);\n}\n' > "$WORK/tests/c.c"
printf '#include "pty_stdio.h"\n#include "k.h"\nstatic void t(void) {\n    run("a|b|", x || y);\n}\n' > "$WORK/tests/d.c"
printf 'static void u(void) {\n    run("\\033|q");\n}\n' > "$WORK/tests/k.h"
got=$(count_waits "$WORK")
want=$(printf 'tests/a.c f 2\ntests/a.c g 1\ntests/b.sh - 1\ntests/b.sh h 1\ntests/c.c p 2\ntests/d.c t:steps 2\ntests/k.h u:steps 1')
[ "$got" = "$want" ] && ok "the check counts sleeps, settles, polls and key steps per function, not comments" || bad "count: $got"
printf '# head\ntests/a.c f 2 a reason\ntests/a.c g 1\ntests/b.sh h 1 left for the next review\n' > "$WORK/list"
[ "$(unexplained "$WORK/list")" = "$(printf 'tests/a.c g 1\ntests/b.sh h 1 left for the next review')" ] \
    && ok "a line without a real reason is found" || bad "reason check: $(unexplained "$WORK/list")"
rm -f -- "$WORK/tests/a.c" "$WORK/tests/b.sh" "$WORK/tests/c.c" "$WORK/tests/d.c" "$WORK/tests/k.h" "$WORK/list"
rmdir "$WORK/tests" "$WORK"

# A wait has no number at the call, no limit is scaled and none waits for the
# load to fall (policies/test-strategies-model.md, pattern 3).
timed_waits() {  # timed_waits DIR
    grep -rnE 'wait_for +"?[0-9]|WAIT_MS|WAIT_SCALE|wait_scale|quiet_machine|loadavg|getloadavg|pty_settle|pty_wait_for\([^()]*, *[0-9]+\)' \
        "$1" --include='*.c' --include='*.h' --include='*.inc' --include='*.sh' \
        --exclude=run_wait_audit.sh
}
printf 'wait_for 5 true\n' > build/wait-audit-bad-$$.sh
[ -n "$(timed_waits build/wait-audit-bad-$$.sh)" ] && ok "a timed wait is found" || bad "a timed wait is not found"
rm -f -- "build/wait-audit-bad-$$.sh"
found=$(timed_waits tests)
[ -z "$found" ] && ok "no timed, scaled or quiet-machine wait" || bad "timed waits: $found"

if diff <(allowed tests/wait-allow.txt) <(count_waits .); then
    ok "no duration wait beyond tests/wait-allow.txt"
else
    bad "duration waits differ from tests/wait-allow.txt (< allowed, > found): wait for an event; a removed wait lowers the list"
fi
none=$(unexplained tests/wait-allow.txt)
[ -z "$none" ] && ok "every allowed wait has its reason" || bad "no reason: $none"
echo "Passed: $PASSED / $((PASSED + FAILED))"
[ "$FAILED" -eq 0 ]
