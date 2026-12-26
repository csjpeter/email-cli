#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Peter Csaszar (Császár Péter)
# Created: 2026-12-26
# Tests add-account and config password with --password-stdin on the built program.

# EMAIL-382: a program sets up an account with no wizard and no terminal; the
# password comes from standard input and is in no output.  The sign-in with a
# server that answers is the unit suite's (test_main_cli); here the refusals
# and an unreachable host, which must save nothing.
set -u
cd "$(dirname "$(readlink -f "$0")")/../.." || exit 1
ROOT="$PWD"
BIN="${EMAIL_TEST_BIN_DIR:-$ROOT/bin}"
PASSED=0; FAILED=0
ok()  { echo "  [PASS] $1"; PASSED=$((PASSED + 1)); }
bad() { echo "  [FAIL] $1"; FAILED=$((FAILED + 1)); }

WORK="$ROOT/build/scripted-account-$$"
mkdir -p "$WORK/home" || exit 1
trap '( cd "$WORK" && rm -rf home out ) && rmdir "$WORK"' EXIT
if [ ! -x "$BIN/email-cli" ]; then bad "0.0 $BIN/email-cli is not built"; echo "Passed: $PASSED / $((PASSED + FAILED))"; exit 1; fi

run() {  # run INPUT ARG...: output and status in OUT and RC; no terminal, nothing hidden
    local input="$1"; shift
    OUT=$(printf '%s' "$input" | HOME="$WORK/home" "$BIN/email-cli" "$@" 2>&1); RC=$?
}
expect() {  # expect NAME TEXT: the output holds TEXT and the status is 1
    if [ "$RC" -eq 1 ] && printf '%s' "$OUT" | grep -qF -- "$2"; then ok "$1"
    else bad "$1 (status $RC): $OUT"; fi
}
ARGS=(add-account --type imap --email np@test.local --imap-host localhost:1 --smtp-host localhost:1 --password-stdin)

run "" "${ARGS[@]}";                         expect "1.1 no password on standard input" "no password on standard input"
run $'\n' "${ARGS[@]}";                      expect "1.2 an empty line" "is empty: no password"
run $'x\n' add-account --type gmail --email g@test.local --password-stdin
expect "1.3 --type gmail with --password-stdin" "not available with --password-stdin"
run $'x\n' add-account --type imap --email np@test.local --password secret76
expect "1.4 a password argument" "never an argument"
if printf '%s' "$OUT" | grep -q secret76; then bad "1.5 the argument is echoed"; else ok "1.5 the argument is not echoed"; fi
run $'pw76secret\n' "${ARGS[@]}";            expect "2.1 an unreachable host names the sign-in" "IMAP sign-in to imaps://localhost:1"
if printf '%s' "$OUT" | grep -q pw76secret; then bad "2.2 the password is in the output"; else ok "2.2 the password is not in the output"; fi
if [ -e "$WORK/home/.config/email-cli/accounts/np@test.local" ]; then bad "2.3 an account was saved"; else ok "2.3 nothing was saved"; fi
run "" help add-account
if [ "$RC" -eq 0 ] && printf '%s' "$OUT" | grep -qF -- "--password-stdin"; then ok "3.1 the help page shows the form"; else bad "3.1 help add-account: $OUT"; fi

echo "Passed: $PASSED / $((PASSED + FAILED))"
[ "$FAILED" -eq 0 ]
