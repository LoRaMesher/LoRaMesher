#!/usr/bin/env bash
# Compiles every source file of src/ with g++ (syntax only) and turns the
# warning classes below into errors. These classes have no finding in the
# library, so a new one fails the check.
#
# Usage: scripts/check_warnings.sh [deps-dir]
#   deps-dir  holds RadioLib/ and googletest/ as PlatformIO downloads them.
#             Default: <repo>/.pio/libdeps/test_native_profile
#             (created by: pio pkg install -e test_native_profile)
# Environment: CXX (default g++), JOBS (default: number of processors).
#
# Not enforced yet, because the library still has findings in them:
# -Wconversion, -Wsign-conversion, -Wdouble-promotion, -Wold-style-cast,
# -Wuseless-cast. Move a class into ERROR_CLASSES when it reaches zero.
set -uo pipefail

REPO=$(cd "$(dirname "$0")/.." && pwd)
DEPS=${1:-$REPO/.pio/libdeps/test_native_profile}
CXX=${CXX:-g++}
JOBS=${JOBS:-$(nproc)}

ERROR_CLASSES="-Wall -Wextra -Wpedantic -Wshadow -Wformat=2 -Wnull-dereference \
-Wcast-align -Wduplicated-cond -Wlogical-op"

GT=$DEPS/googletest
for d in "$DEPS/RadioLib/src" "$GT/googletest/include" "$GT/googlemock/include"; do
    [ -d "$d" ] || { echo "missing $d (run: pio pkg install -e test_native_profile)"; exit 2; }
done

LOGS=$(mktemp -d)
trap 'rm -rf "$LOGS"' EXIT
export LM_LOGS="$LOGS"
export LM_CHECK="$CXX -std=gnu++20 -fsyntax-only -DDEBUG -I$REPO/src \
-isystem $DEPS/RadioLib/src -isystem $GT/googletest/include \
-isystem $GT/googlemock/include $ERROR_CLASSES -Werror"

cd "$REPO"
find src -name '*.cpp' | sort > "$LOGS/files.txt"
xargs -P "$JOBS" -I{} bash -c '
    log="$LM_LOGS/$(echo "{}" | tr "/" "_").log"
    $LM_CHECK "{}" > "$log" 2>&1 || echo "{}" >> "$LM_LOGS/failed.txt"' \
    < "$LOGS/files.txt"

total=$(wc -l < "$LOGS/files.txt")
if [ -s "$LOGS/failed.txt" ]; then
    cat "$LOGS"/*.log | grep -E 'error:|warning:' | sort -u
    echo "check_warnings: $(sort -u "$LOGS/failed.txt" | wc -l) of $total files have findings"
    exit 1
fi
echo "check_warnings: $total files, no finding in: $ERROR_CLASSES"
