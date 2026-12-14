#!/usr/bin/env bash
#
# Runs each given scenario twice in parallel and checks that both runs print
# byte-identical result lines. Usage:
#   tools/lmsim/check_determinism.sh tools/lmsim/scenarios/*.json [-- lmsim args]

set -euo pipefail

REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
SIM="$REPO/scripts/sim.sh"

scenarios=()
while [[ $# -gt 0 && "$1" != "--" ]]; do
    scenarios+=("$1")
    shift
done
[[ "${1:-}" == "--" ]] && shift
[[ ${#scenarios[@]} -gt 0 ]] || { echo "usage: $0 scenario.json... [-- lmsim args]" >&2; exit 2; }

bash "$SIM" build lmsim >/dev/null
LMSIM="$(bash "$SIM" _lmsim_path)"
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT

status=0
for scenario in "${scenarios[@]}"; do
    name="$(basename "$scenario" .json)"
    start=$EPOCHREALTIME
    "$LMSIM" "$scenario" "$@" >"$work/$name.1" 2>"$work/$name.1.err" &
    first=$!
    "$LMSIM" "$scenario" "$@" >"$work/$name.2" 2>"$work/$name.2.err" &
    second=$!
    wait "$first" && wait "$second" || {
        echo "FAIL $name: lmsim failed"
        cat "$work/$name.1.err" "$work/$name.2.err" >&2
        status=1
        continue
    }
    end=$EPOCHREALTIME
    wall="$(awk -v a="$start" -v b="$end" 'BEGIN { printf "%.2f", b - a }')"
    if cmp -s "$work/$name.1" "$work/$name.2"; then
        echo "OK   $name: identical result lines ($(wc -c <"$work/$name.1") bytes, ${wall} s for both runs)"
    else
        echo "FAIL $name: the two runs differ"
        diff <(tr ',' '\n' <"$work/$name.1") <(tr ',' '\n' <"$work/$name.2") | head -20
        status=1
    fi
done
exit $status
