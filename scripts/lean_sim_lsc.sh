#!/usr/bin/env bash
#
# Runs the measured scenarios of the Lean protocol LSC (10-node line and
# 5 x 5 grid, the grid with hidden terminals inside LSC's class Class3, and
# the same grid with a learn pattern too short for it; physical channel,
# random boots, alarms and telemetry) and sets them next to the bounds proven
# in Lean. Linux or WSL.
#
#   LORAMESHER_LEAN_PROJECT_DIR=/path/to/lean/project \
#       bash scripts/lean_sim_lsc.sh <lsc_bounds.json> <out-dir> [seed ...]
#
# <lsc_bounds.json> is written in the Lean project (any platform) by
#   lake env lean --run MeshProto/LSC/SimBounds.lean lsc_bounds.json
# Seeds default to 1 2. Every (scenario, seed) runs twice in its own
# process, all in parallel (LORAMESHER_LSC_SCENARIOS picks the scenarios);
# tools/lean_proto/compare_lsc.py then writes
# {rows, meta} JSON files to <out-dir> and exits with 1 when a measured
# value exceeds its proven bound in a scenario inside the hypotheses.

set -euo pipefail

REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BOUNDS="${1:?lsc_bounds.json of MeshProto/LSC/SimBounds.lean}"
OUT="${2:?output directory}"
shift 2
SEEDS=("$@")
if [[ ${#SEEDS[@]} -eq 0 ]]; then
    SEEDS=(1 2)
fi
LEAN_PROJECT="${LORAMESHER_LEAN_PROJECT_DIR:?set LORAMESHER_LEAN_PROJECT_DIR to the Lean project}"
HASH="$(printf '%s' "$REPO" | cksum | cut -d' ' -f1)"
export LORAMESHER_SIM_BUILD_DIR="${LORAMESHER_LEAN_BUILD_DIR:-$HOME/.cache/loramesher-sim/$(basename "$REPO")-lean-$HASH}"
export LORAMESHER_SIM_CMAKE_ARGS="-DLORAMESHER_LEAN_PROTOCOLS=ON -DLORAMESHER_LEAN_PROJECT_DIR=$LEAN_PROJECT${LORAMESHER_LEAN_PREFIX:+ -DLORAMESHER_LEAN_PREFIX=$LORAMESHER_LEAN_PREFIX}"

if [[ ! -f "$LORAMESHER_SIM_BUILD_DIR/CMakeCache.txt" ]]; then
    bash "$REPO/scripts/sim.sh" configure
fi
cmake --build "$LORAMESHER_SIM_BUILD_DIR" --target lean_proto_lsc
BIN="$LORAMESHER_SIM_BUILD_DIR/tools/lean_proto/lean_proto_lsc"

RAW="$OUT/raw"
mkdir -p "$RAW"
pids=()
for scenario in ${LORAMESHER_LSC_SCENARIOS:-line10 grid25 grid25h grid25h_fast}; do
    for seed in "${SEEDS[@]}"; do
        stem="${scenario}_lsc_seed${seed}"
        (cd /tmp && "$BIN" "$scenario" "$seed" "$RAW/$stem.json" \
            > "$RAW/$stem.log" 2>&1) &
        pids+=($!)
    done
done
status=0
for pid in "${pids[@]}"; do
    wait "$pid" || status=1
done
if [[ $status -ne 0 ]]; then
    echo "a scenario failed or its two runs differ (see $RAW/*.log)" >&2
fi

# Commits for the meta of the JSON files; git of a worktree made on Windows
# cannot be read from WSL, so they can be given in the environment
commit() { git -C "$1" rev-parse --short HEAD 2>/dev/null || echo unknown; }
branch() { git -C "$1" rev-parse --abbrev-ref HEAD 2>/dev/null || echo unknown; }
python3 "$REPO/tools/lean_proto/compare_lsc.py" --raw "$RAW" --bounds "$BOUNDS" --out "$OUT" \
    --meta "loramesher_commit=${LORAMESHER_COMMIT:-$(commit "$REPO")}" \
    --meta "loramesher_branch=${LORAMESHER_BRANCH:-$(branch "$REPO")}" \
    --meta "lean_commit=${LEAN_COMMIT:-$(commit "$LEAN_PROJECT")}" \
    --meta "lean_branch=${LEAN_BRANCH:-$(branch "$LEAN_PROJECT")}" || status=1
exit $status
