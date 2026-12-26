#!/usr/bin/env bash
# Replays the stored inputs through the harnesses built by build.sh. This is a
# regression test: it runs every input once and finds nothing new.
#
# Usage: test/fuzz/replay.sh <out-dir>
#
#   corpus/<harness>.tar.gz          every input must run clean
#   saved-inputs/<harness>/<file>    every input must run clean, except the
#                                    ones listed in known-failing.txt
#   known-failing.txt                inputs that still make a harness stop.
#                                    They are run and reported, and they never
#                                    change the exit code.
#
# Exit code 1 when an input outside known-failing.txt fails. When
# GITHUB_STEP_SUMMARY is set, the result table is appended to it.
set -uo pipefail

HERE=$(cd "$(dirname "$0")" && pwd)
OUT=${1:?usage: replay.sh <out-dir>}
OUT=$(cd "$OUT" && pwd)
BIN=$OUT/bin
WORK=$OUT/replay
rm -rf "$WORK"
mkdir -p "$WORK"

export ASAN_OPTIONS=detect_leaks=1:abort_on_error=0:symbolize=1:allocator_may_return_null=1
export UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1
unset LM_FUZZ_SKIP
LIMITS="-timeout=60 -rss_limit_mb=2048"

SUMMARY=$WORK/summary.md
failures=0
{
    echo "## Robustness replay"
    echo
    echo "| Harness | Corpus inputs | Corpus result | Saved inputs passed | Saved inputs failed |"
    echo "|---|---:|---|---:|---:|"
} > "$SUMMARY"
: > "$WORK/known-failing-report.txt"
: > "$WORK/unexpected.txt"

is_known_failing() {
    grep -v '^[[:space:]]*#' "$HERE/known-failing.txt" | awk '{print $1}' | grep -qxF "$1"
}

for bin in "$BIN"/fuzz_*; do
    h=$(basename "$bin")
    corpus_count=0
    corpus_result="no corpus"
    if [ -f "$HERE/corpus/$h.tar.gz" ]; then
        mkdir -p "$WORK/$h/corpus"
        tar -xzf "$HERE/corpus/$h.tar.gz" -C "$WORK/$h/corpus"
        corpus_count=$(find "$WORK/$h/corpus" -type f | wc -l)
        if ("$bin" -runs=0 $LIMITS -artifact_prefix="$WORK/$h/failed-" \
            "$WORK/$h/corpus") > "$WORK/$h/corpus.log" 2>&1; then
            corpus_result="passed"
        else
            corpus_result="FAILED"
            failures=$((failures + 1))
            echo "$h: a corpus input failed, see $WORK/$h/corpus.log" >> "$WORK/unexpected.txt"
            tail -60 "$WORK/$h/corpus.log"
        fi
    fi
    passed=0
    failed=0
    if [ -d "$HERE/saved-inputs/$h" ]; then
        for f in "$HERE/saved-inputs/$h"/*; do
            [ -f "$f" ] || continue
            id="$h/$(basename "$f")"
            log="$WORK/$h/$(basename "$f").log"
            mkdir -p "$WORK/$h"
            if ("$bin" $LIMITS -artifact_prefix="$WORK/$h/failed-" "$f") > "$log" 2>&1; then
                passed=$((passed + 1))
                if is_known_failing "$id"; then
                    echo "NOW PASSES   $id (remove its line from known-failing.txt)" >> "$WORK/known-failing-report.txt"
                fi
            else
                why=$(grep -a -m1 -E 'INVARIANT VIOLATED|ERROR: AddressSanitizer|runtime error|ERROR: libFuzzer' "$log" |
                    sed -E 's/^==[0-9]+==//; s/ on address.*//' | cut -c1-120)
                if is_known_failing "$id"; then
                    echo "still fails  $id: $why" >> "$WORK/known-failing-report.txt"
                else
                    failed=$((failed + 1))
                    failures=$((failures + 1))
                    echo "$id: $why" >> "$WORK/unexpected.txt"
                    tail -40 "$log"
                fi
            fi
        done
    fi
    echo "| \`$h\` | $corpus_count | $corpus_result | $passed | $failed |" >> "$SUMMARY"
done

{
    echo
    echo "### Known-failing inputs (reported, they do not fail the job)"
    echo
    echo '```'
    if [ -s "$WORK/known-failing-report.txt" ]; then cat "$WORK/known-failing-report.txt"; else echo "none"; fi
    echo '```'
    echo
    echo "### Unexpected failures"
    echo
    echo '```'
    if [ -s "$WORK/unexpected.txt" ]; then cat "$WORK/unexpected.txt"; else echo "none"; fi
    echo '```'
} >> "$SUMMARY"

cat "$SUMMARY"
if [ -n "${GITHUB_STEP_SUMMARY:-}" ]; then cat "$SUMMARY" >> "$GITHUB_STEP_SUMMARY"; fi

# A listed input that is not in the tree is a stale line.
while read -r id _; do
    case "$id" in ''|'#'*) continue ;; esac
    if [ ! -f "$HERE/saved-inputs/$id" ]; then
        echo "known-failing.txt lists $id, which is not in saved-inputs/"
        failures=$((failures + 1))
    fi
done < "$HERE/known-failing.txt"

if [ "$failures" -ne 0 ]; then
    echo "replay: $failures unexpected failure(s)"
    exit 1
fi
echo "replay: every input outside known-failing.txt ran clean"
