#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Peter Csaszar (Császár Péter)
# Created: 2026-11-28
# The one wait of the shell tests: poll a condition, end when it holds.

# Sourced by the shell suites (". tests/common/wait.sh").  A wait checks its
# condition every WAIT_POLL_S seconds and returns the moment it holds.  It has
# no limit of its own: WAIT_HANG_S is the one hang limit, and a wait that
# reaches it names what it waited for and ends the suite
# (policies/test-strategies-model.md, pattern 3; EMAIL-371).  The C tests have
# the same in tests/common/test_scratch.c (test_wait_until).

WAIT_POLL_S=0.05
: "${WAIT_HANG_S:=300}"

# wait_for CMD [ARG...]: run CMD until it succeeds.  CMD's own output is not
# hidden.
wait_for() {
    local end=$(( SECONDS + WAIT_HANG_S ))
    until "$@"; do
        if [ "$SECONDS" -ge "$end" ]; then
            echo "HANG ${BASH_SOURCE[1]}:${BASH_LINENO[0]}: waited up to the hang limit (${WAIT_HANG_S} s) for: $*" >&2
            exit 1
        fi
        sleep "$WAIT_POLL_S"   # the poll interval, not a guess at a duration
    done
}

# port_listens PORT: something listens on TCP PORT (ss, so no connection is
# made: a mock that counts its connections sees none).
port_listens() {
    ss -ltnH "sport = :$1" | grep -q .
}

# port_closed PORT: nothing listens on TCP PORT.
port_closed() {
    ! port_listens "$1"
}

# no_mocks_left PREFIX: succeeds when no process whose command line starts
# with PREFIX (the path of the runner's own mock binaries) is left; one that
# is gets named and killed, and the call fails (EMAIL-339).
no_mocks_left() {
    local left rc=0 pid
    left=$(pgrep -af "^$1") || rc=$?
    [ "$rc" -ne 1 ] || return 0
    if [ "$rc" -ne 0 ]; then echo "  [FAIL] pgrep failed ($rc)" >&2; return 1; fi
    echo "  [FAIL] mock servers left running (killed):" >&2
    echo "$left" >&2
    for pid in $(echo "$left" | cut -d' ' -f1); do
        kill "$pid" || echo "  kill $pid failed" >&2
    done
    return 1
}
