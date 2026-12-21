#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Peter Csaszar (Császár Péter)
# Created: 2026-11-20
# Tests the work queue of manage.sh (EMAIL-319).

# The queue runs the items on several workers, keeps each item's output whole,
# serialises the items of one resource mark, and gives the verdicts of a serial run.
set -u
cd "$(dirname "$(readlink -f "$0")")/../.." || exit 1
ROOT="$PWD"
WORK="$ROOT/build/queue-test-$$"
PASSED=0; FAILED=0
ok()  { echo "  [PASS] $1"; PASSED=$((PASSED + 1)); }
bad() { echo "  [FAIL] $1"; FAILED=$((FAILED + 1)); }
mkdir -p "$WORK/result/log" || exit 1

# Load only the functions under test from manage.sh.
BUILD_DIR="$WORK"; RESULT_DIR="$WORK/result"; R_VERB=qt; R_PREFIX=""
R_SUITES=(); R_BAD=0
result_write() { :; }
# shellcheck disable=SC1090
source <(sed -n '/^count_assertions() {/,/^}/p' "$ROOT/manage.sh")
# shellcheck disable=SC1090
source <(sed -n '/^# suite_verdict RC LOG/,/^# The suites of the verbs, defined once/p' "$ROOT/manage.sh")
QUEUE_WEIGHTS="$WORK/weights"

# shellcheck source=../common/wait.sh
. "$ROOT/tests/common/wait.sh"
export -f wait_for
export WAIT_POLL_S WAIT_HANG_S

# waiter: a flock of another item is blocked on the lock this item holds (its
# fd 8).  /proc/locks does not show it in a container, the process does.
waiter() {
    local lock p st
    lock=$(readlink /proc/self/fd/8)
    for p in $(pgrep -x flock); do
        [ "$(readlink "/proc/$p/fd/8")" = "$lock" ] || continue
        read -r _ _ st _ < "/proc/$p/stat" && [ "$st" = S ] && return 0
    done
    return 1
}
export -f waiter

# an item: prints five lines, then a Tests Run summary.  With BARRIER=N it
# waits after its first line until N items have started: only items that run at
# once can pass, and their outputs are written at the same time.
cat > "$WORK/item.sh" <<'EOS'
#!/bin/bash
tag="$1"; res="${2:-0}"
echo "$tag line 1"
if [ -n "${BARRIER:-}" ]; then
    : > "$BARRIER_DIR/started-$tag"
    all_started() { [ "$(ls "$BARRIER_DIR" | grep -c '^started-')" -ge "$BARRIER" ]; }
    wait_for all_started
fi
for i in 2 3 4 5; do echo "$tag line $i"; done
printf 'Tests Run: 5\nTests Failed: %s\n' "$res"
[ "$res" -eq 0 ]
EOS
chmod +x "$WORK/item.sh"

# 1. five items on 5 workers run at once (each waits for all of them to start)
export MANAGE_JOBS=5
queue_begin
for n in a b c d e; do queue_add "item-$n" - "$WORK" "$WORK/item.sh" "$n"; done
mkdir "$WORK/barrier" || exit 1
BARRIER=5 BARRIER_DIR="$WORK/barrier" queue_run > "$WORK/out1" 2>&1; rc=$?
[ "$rc" -eq 0 ] && [ "${#R_SUITES[@]}" -eq 5 ] && ok "1.1 five items pass, five suites recorded" || bad "1.1 (rc=$rc, ${#R_SUITES[@]} suites)"
[ "$(ls "$WORK/barrier" | wc -l)" -eq 5 ] && ! grep -q HANG "$WORK/out1" && ok "1.2 the items ran in parallel" || bad "1.2 the items did not run at once"

# 2. the output of an item is whole: its five lines follow each other
whole=1
for n in a b c d e; do
    first=$(grep -n "^$n line 1" "$WORK/out1" | cut -d: -f1)
    last=$(grep -n "^$n line 5" "$WORK/out1" | cut -d: -f1)
    if [ -z "$first" ] || [ -z "$last" ] || [ $((last - first)) -ne 4 ]; then whole=0; fi
done
[ "$whole" -eq 1 ] && ok "2.1 no output of two items mixes" || bad "2.1 output mixed"
[ -s "$RESULT_DIR/log/qt-item-a.log" ] && ok "2.2 each item has a log of its own" || bad "2.2 no item log"

# 3. a failing item fails the step, the others keep their verdicts
R_SUITES=(); R_BAD=0
queue_begin
queue_add ok-1 - "$WORK" "$WORK/item.sh" x
queue_add bad-1 - "$WORK" "$WORK/item.sh" y 1
queue_add ok-2 - "$WORK" "$WORK/item.sh" z
queue_run > "$WORK/out3" 2>&1; rc=$?
if [ "$rc" -ne 0 ] && [ "$R_BAD" -eq 1 ] && printf '%s\n' "${R_SUITES[@]}" | grep -q '^bad-1 fail ' \
    && [ "$(printf '%s\n' "${R_SUITES[@]}" | grep -c ' pass ')" -eq 2 ]; then
    ok "3.1 one failing item: step fails, the others pass"
else bad "3.1 (rc=$rc bad=$R_BAD: ${R_SUITES[*]})"; fi
[ "${R_SUITES[0]%% *}" = ok-1 ] && [ "${R_SUITES[2]%% *}" = ok-2 ] && ok "3.2 verdicts are in registration order" || bad "3.2"

# 4. items with one resource mark never overlap
cat > "$WORK/res.sh" <<'EOS'
#!/bin/bash
d="$1"
mkdir "$d/in" || { echo "OVERLAP"; : > "$d/overlap"; exit 1; }
# The first holder keeps the resource until another item is blocked on its
# lock or has overlapped: the state the check is about.
contended() { [ -e "$d/overlap" ] || waiter; }
if mkdir "$d/first"; then wait_for contended; fi
rmdir "$d/in"
printf 'Tests Run: 1\nTests Failed: 0\n'
EOS
chmod +x "$WORK/res.sh"
R_SUITES=(); R_BAD=0
queue_begin
for n in 1 2 3 4; do queue_add "res-$n" shared "$WORK" "$WORK/res.sh" "$WORK"; done
queue_run > "$WORK/out4" 2>&1; rc=$?
[ "$rc" -eq 0 ] && ! grep -q OVERLAP "$WORK/out4" && ok "4.1 items of one resource ran one at a time" || bad "4.1 (rc=$rc)"

# 5. one worker is the serial run: same names and verdicts
export MANAGE_JOBS=1
R_SUITES=(); R_BAD=0
queue_begin
queue_add ok-1 - "$WORK" "$WORK/item.sh" x
queue_add bad-1 - "$WORK" "$WORK/item.sh" y 1
queue_add ok-2 - "$WORK" "$WORK/item.sh" z
queue_run > "$WORK/out5" 2>&1
got=$(printf '%s\n' "${R_SUITES[@]}" | awk '{ print $1, $2, $3, $4 }')
want=$(printf 'ok-1 pass 5 0\nbad-1 fail 5 1\nok-2 pass 5 0')
[ "$got" = "$want" ] && ok "5.1 one worker gives the serial names and verdicts" || bad "5.1: $got"

# 6. a hanging item is ended by the time limit and gives "timeout"
export MANAGE_JOBS=2
R_SUITES=(); R_BAD=0
cat > "$WORK/hang.sh" <<'EOS'
#!/bin/bash
exec tail -f /dev/null   # an item that never ends
EOS
chmod +x "$WORK/hang.sh"
queue_begin
queue_add hang-1 - "$WORK" "$WORK/hang.sh"
QUEUE_ITEM_TIMEOUT_S=1 queue_run > "$WORK/out6" 2>&1; rc=$?
[ "$rc" -ne 0 ] && [[ "${R_SUITES[0]}" == "hang-1 timeout "* ]] && ok "6.1 a hanging item is a timeout" || bad "6.1 (rc=$rc: ${R_SUITES[*]})"

# 7. the seconds of an item do not hold the wait for the lock of its resource
cat > "$WORK/two.sh" <<'EOS'
#!/bin/bash
d="$1"
q=$(dirname "$(readlink /proc/self/fd/8)")      # the queue's own directory
# the first holder looks, while the other item waits for the lock, how many
# items the queue has started to time
if mkdir "$d/first-lock"; then wait_for waiter; ls "$q"/*.start | wc -l > "$d/starts"; fi
printf 'Tests Run: 1\nTests Failed: 0\n'
EOS
chmod +x "$WORK/two.sh"
R_SUITES=(); R_BAD=0
queue_begin
queue_add lock-1 shared "$WORK" "$WORK/two.sh" "$WORK"
queue_add lock-2 shared "$WORK" "$WORK/two.sh" "$WORK"
queue_run > "$WORK/out7" 2>&1
[ "$(cat "$WORK/starts")" -eq 1 ] && ok "7.1 a locked item's seconds start when it runs" || bad "7.1 (${R_SUITES[*]})"

# 8. the worker count is MANAGE_JOBS, else the JOBS the devboard exports
unset MANAGE_JOBS
R_SUITES=(); R_BAD=0
queue_begin
for n in a b c; do queue_add "jobs-$n" - "$WORK" "$WORK/item.sh" "$n"; done
JOBS=2 queue_run > "$WORK/out8" 2>&1
grep -q ' 3 items, 2 workers ' "$WORK/out8" && ok "8.1 JOBS limits the workers" || bad "8.1: $(grep items "$WORK/out8")"

# Our own files, by literal name.
( cd "$WORK" && rm -f -- barrier/started-a barrier/started-b barrier/started-c barrier/started-d barrier/started-e starts \
    && rmdir barrier first first-lock ) || echo "cleanup failed in $WORK"
( cd "$WORK" && rm -f -- ./item.sh ./res.sh ./out1 ./out3 ./out4 ./out5 ./out6 ./out7 ./out8 ./hang.sh ./two.sh ./weights ./result/log/qt-*.log \
    && rmdir result/log result ) || echo "cleanup failed in $WORK"
rmdir "$WORK"
echo "Passed: $PASSED / $((PASSED + FAILED))"
[ "$FAILED" -eq 0 ]
