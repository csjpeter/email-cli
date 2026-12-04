#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Peter Csaszar (Császár Péter)
# Created: 2026-12-04
# lcov tracefiles per kind of test, and their unions, from the raw counters.

# EMAIL-330: BUILD/coverage/KIND holds the .gcda only the suites of KIND wrote
# (GCOV_PREFIX: the object's absolute path below it; a counter that was written
# beside its object instead is below KIND/_stray, at its path from ROOT).  The
# .gcno stay in the build tree.  Writes, for the product code only:
#   BUILD/coverage-KIND.info      one per KIND
#   BUILD/coverage-external.info  every KIND but unit, a union per line
#   BUILD/coverage.info           every KIND, a union per line
# A line that was never run is in every file with a count of 0.  Nothing is run
# again and no counter is changed.  Usage: coverage_capture.sh ROOT BUILD KIND...
set -eu -o pipefail
[ $# -ge 3 ] || { echo "usage: coverage_capture.sh ROOT BUILD KIND..." >&2; exit 2; }
root=$(cd "$1" && pwd -P)
build=$(cd "$2" && pwd -P)
shift 2
# The scratch of this script: copies of the notes and counters, and tracefiles.
work="$build/coverage-work"
mkdir -p "$work"
find "$work" -type f -delete

product=("$root/src/*" "$root/libemail/src/*" "$root/libemail-client/src/*" "$root/libemail-client/include/*")
extract() {  # extract RAW OUT
    lcov --quiet --extract "$1" --ignore-errors unused,empty "${product[@]}" --output-file "$2"
}

# The baseline: every line of every built object, count 0.  Only the
# directories of the build tree are named, never the counters or this work.
find "$build" -name '*.gcno' -not -path "$build/coverage/*" -not -path "$work/*" > "$work/notes.list"
[ -s "$work/notes.list" ] || { echo "ERROR: no .gcno file under $build" >&2; exit 1; }
mapfile -t tops < <(awk -v b="$build/" '{ s = substr($0, length(b) + 1); sub(/\/.*/, "", s); print b s }' \
    "$work/notes.list" | sort -u)
dirs=()
for d in "${tops[@]}"; do dirs+=(--directory "$d"); done
lcov --quiet --capture --initial "${dirs[@]}" --output-file "$work/baseline.info"

all=(--add-tracefile "$work/baseline.info")
external=(--add-tracefile "$work/baseline.info")
for kind in "$@"; do
    data="$build/coverage/$kind"
    [ -d "$data" ] || { echo "ERROR: no counter directory $data" >&2; exit 1; }
    pairs="$work/$kind"
    n=0
    while IFS= read -r gcda; do
        rel=${gcda#"$data/"}
        case "$rel" in
            _stray/*) notes="$root/${rel#_stray/}" ;;
            *) notes="/$rel" ;;
        esac
        notes="${notes%.gcda}.gcno"
        [ -f "$notes" ] || { echo "ERROR: no .gcno for $gcda (looked for $notes)" >&2; exit 1; }
        # lcov reads a counter file beside its notes file: a copy of the pair
        mkdir -p "$pairs/$n"
        cp "$notes" "$pairs/$n/"
        cp "$gcda" "$pairs/$n/"
        n=$((n + 1))
    done < <(find "$data" -name '*.gcda')
    [ "$n" -gt 0 ] || { echo "ERROR: the $kind suites wrote no counter" >&2; exit 1; }
    lcov --quiet --capture --directory "$pairs" --output-file "$work/$kind.info"
    lcov --quiet --add-tracefile "$work/baseline.info" --add-tracefile "$work/$kind.info" \
         --output-file "$work/$kind-full.info"
    extract "$work/$kind-full.info" "$build/coverage-$kind.info"
    all+=(--add-tracefile "$work/$kind.info")
    [ "$kind" = unit ] || external+=(--add-tracefile "$work/$kind.info")
done
lcov --quiet "${all[@]}" --output-file "$work/all.info"
extract "$work/all.info" "$build/coverage.info"
lcov --quiet "${external[@]}" --output-file "$work/external.info"
extract "$work/external.info" "$build/coverage-external.info"
# the copies of the notes must not be taken for the build tree's by a later reader
find "$work" -type f \( -name '*.gcno' -o -name '*.gcda' \) -delete
