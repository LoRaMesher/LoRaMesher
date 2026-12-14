#!/usr/bin/env bash
#
# Builds and runs the tests of the protocols compiled from Lean
# (tools/lean_proto) in the simulation profile, in a build directory of
# their own. Linux or WSL, with a Linux Lean toolchain of the version of the
# Lean project (elan: `elan toolchain install leanprover/lean4:<version>`).
#
#   LORAMESHER_LEAN_PROJECT_DIR=/path/to/lean/project bash scripts/lean_proto.sh [gtest args]
#
# The Lean project must have been built (`lake build MeshProto.Export`) so
# that .lake/build/ir holds the generated C.

set -euo pipefail

REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
LEAN_PROJECT="${LORAMESHER_LEAN_PROJECT_DIR:?set LORAMESHER_LEAN_PROJECT_DIR to the Lean project}"
HASH="$(printf '%s' "$REPO" | cksum | cut -d' ' -f1)"
export LORAMESHER_SIM_BUILD_DIR="${LORAMESHER_LEAN_BUILD_DIR:-$HOME/.cache/loramesher-sim/$(basename "$REPO")-lean-$HASH}"
export LORAMESHER_SIM_CMAKE_ARGS="-DLORAMESHER_LEAN_PROTOCOLS=ON -DLORAMESHER_LEAN_PROJECT_DIR=$LEAN_PROJECT${LORAMESHER_LEAN_PREFIX:+ -DLORAMESHER_LEAN_PREFIX=$LORAMESHER_LEAN_PREFIX}"

if [[ ! -f "$LORAMESHER_SIM_BUILD_DIR/CMakeCache.txt" ]]; then
    bash "$REPO/scripts/sim.sh" configure
fi
cmake --build "$LORAMESHER_SIM_BUILD_DIR" --target lean_proto_tests
exec "$LORAMESHER_SIM_BUILD_DIR/tools/lean_proto/lean_proto_tests" "$@"
