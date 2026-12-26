#!/usr/bin/env bash
# Runs clang-tidy with the narrow check list of scripts/clang-tidy-ci.yaml over
# the library sources (mocks excluded) and prints the unique findings.
#
# Usage: scripts/run_clang_tidy.sh [--report-only] [deps-dir]
#   --report-only  always exit 0, the findings are only listed
#   deps-dir       holds RadioLib/ and googletest/ as PlatformIO downloads
#                  them. Default: <repo>/.pio/libdeps/test_native_profile
# Environment: CLANG_TIDY (default clang-tidy), JOBS (default: number of
# processors). When GITHUB_STEP_SUMMARY is set, the list is appended to it.
set -uo pipefail

REPORT_ONLY=0
if [ "${1:-}" = "--report-only" ]; then REPORT_ONLY=1; shift; fi
REPO=$(cd "$(dirname "$0")/.." && pwd)
DEPS=${1:-$REPO/.pio/libdeps/test_native_profile}
CLANG_TIDY=${CLANG_TIDY:-clang-tidy}
JOBS=${JOBS:-$(nproc)}

GT=$DEPS/googletest
for d in "$DEPS/RadioLib/src" "$GT/googletest/include" "$GT/googlemock/include"; do
    [ -d "$d" ] || { echo "missing $d (run: pio pkg install -e test_native_profile)"; exit 2; }
done

WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT
cd "$REPO"
find src -name '*.cpp' | grep -v -E '^src/mocks/|SPIMock' | sort > "$WORK/files.txt"

# One compile command per file, the same flags as the native build.
{
    echo "["
    first=1
    while read -r f; do
        [ "$first" = 1 ] || echo ","
        first=0
        printf '{"directory": "%s", "file": "%s", "command": "clang++ -std=gnu++20 -DDEBUG -I%s/src -isystem %s/RadioLib/src -isystem %s/googletest/include -isystem %s/googlemock/include -c %s"}' \
            "$REPO" "$f" "$REPO" "$DEPS" "$GT" "$GT" "$f"
    done < "$WORK/files.txt"
    echo
    echo "]"
} > "$WORK/compile_commands.json"

export LM_TIDY="$CLANG_TIDY -p $WORK --config-file=$REPO/scripts/clang-tidy-ci.yaml --quiet"
export LM_WORK="$WORK"
xargs -P "$JOBS" -I{} bash -c '
    $LM_TIDY "{}" > "$LM_WORK/$(echo "{}" | tr "/" "_").log" 2> /dev/null' \
    < "$WORK/files.txt"

# A finding in a header shows up once per file that includes it.
cat "$WORK"/*.log | grep -E '(warning|error): ' | sed "s|$REPO/||" | sort -u > "$WORK/findings.txt"
count=$(wc -l < "$WORK/findings.txt")
files=$(wc -l < "$WORK/files.txt")

echo "clang-tidy: $count finding(s) in $files files"
cat "$WORK/findings.txt"
if [ -n "${GITHUB_STEP_SUMMARY:-}" ]; then
    {
        echo "## clang-tidy, narrow check list"
        echo
        echo "$count finding(s) in $files files."
        echo
        echo '```'
        cat "$WORK/findings.txt"
        echo '```'
    } >> "$GITHUB_STEP_SUMMARY"
fi

if [ "$count" -ne 0 ] && [ "$REPORT_ONLY" = 0 ]; then
    exit 1
fi
exit 0
