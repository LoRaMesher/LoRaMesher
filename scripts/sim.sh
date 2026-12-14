#!/usr/bin/env bash
#
# Fast simulation profile built with CMake: the library is compiled once, each
# test directory becomes one executable, and everything runs on the
# deterministic fiber RTOS (LORAMESHER_RTOS_SIM). Same compile settings as the
# PlatformIO env test_native_sim. Linux or WSL only.

set -euo pipefail
export LC_NUMERIC=C

REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
DEFAULT_BUILD_DIR="$HOME/.cache/loramesher-sim/$(basename "$REPO")-$(printf '%s' "$REPO" | cksum | cut -d' ' -f1)"
BUILD_DIR="${LORAMESHER_SIM_BUILD_DIR:-$DEFAULT_BUILD_DIR}"

usage() {
    cat <<'EOF'
Usage: scripts/sim.sh <command> [arguments]

  build [suite...]             Build every suite and lmsim, or only the given ones
                               (lmsim is also accepted as a name)
  test <suite> [gtest args]    Build one suite and run it; extra arguments go to GoogleTest
  all [-j N]                   Build every suite, run them in parallel and print a summary
  list                         List the suites
  run <scenario.json> [args]   Build lmsim and run one scenario (tools/lmsim/README.md)
  configure                    Re-run CMake (needed after adding or removing a source file)
  clean                        Delete the build directory

A suite is a test directory below test/, for example
protocols/lora_mesh/services/test_routing, or any unique ending of it (test_routing).

Environment:
  LORAMESHER_SIM_BUILD_DIR   Build directory (default: ~/.cache/loramesher-sim/<repo>-<hash>)
  LORAMESHER_SIM_CMAKE_ARGS  Extra CMake arguments for configure (space separated)
  LORAMESHER_RADIOLIB_SOURCE_DIR, LORAMESHER_GTEST_SOURCE_DIR
                             Local dependency sources used when configuring
  LORAMESHER_TEST_LOG_DIR    Per-test log files (default: <build>/test_logs/<suite>)
  LORAMESHER_LOG, LORAMESHER_LOG_FILE, LORAMESHER_TEST_SEED
                             Passed to the tests unchanged
EOF
}

die() {
    echo "sim.sh: $*" >&2
    exit 2
}

# Prints every suite: a directory below test/ that holds .cpp files itself.
# Mirrors discover_tests() in test/CMakeLists.txt.
list_suites() {
    (cd "$REPO/test" && find . -name '*.cpp' -printf '%h\n') |
        sed 's|^\./||' | sort -u | grep -v '^\.$' | grep -vx 'test_os'
}

target_of() {
    echo "${1//\//_}_tests"
}

resolve_suite() {
    local wanted="${1%/}"
    wanted="${wanted#test/}"
    local all matches
    all="$(list_suites)"
    if grep -qx -- "$wanted" <<<"$all"; then
        echo "$wanted"
        return
    fi
    matches="$(grep -E -- "(^|/)${wanted//./\\.}\$" <<<"$all" || true)"
    if [[ -z "$matches" ]]; then
        die "unknown suite '$1' (see: scripts/sim.sh list)"
    fi
    if [[ "$(wc -l <<<"$matches")" -gt 1 ]]; then
        die "suite '$1' is ambiguous: $(tr '\n' ' ' <<<"$matches")"
    fi
    echo "$matches"
}

# Uses dependency sources already on disk so that configuring works offline:
# RadioLib from the PlatformIO library folder, GoogleTest from the system package.
dependency_args() {
    local radiolib gtest
    for radiolib in "${LORAMESHER_RADIOLIB_SOURCE_DIR:-}" "$REPO"/.pio/libdeps/*/RadioLib; do
        if [[ -n "$radiolib" && -f "$radiolib/CMakeLists.txt" ]]; then
            echo "-DFETCHCONTENT_SOURCE_DIR_RADIOLIB=$radiolib"
            break
        fi
    done
    for gtest in "${LORAMESHER_GTEST_SOURCE_DIR:-}" /usr/src/googletest; do
        if [[ -n "$gtest" && -f "$gtest/CMakeLists.txt" && -d "$gtest/googlemock" ]]; then
            echo "-DFETCHCONTENT_SOURCE_DIR_GOOGLETEST=$gtest"
            break
        fi
    done
}

configure() {
    command -v cmake >/dev/null || die "cmake not found"
    command -v clang++ >/dev/null || die "clang++ not found"
    local args=(-S "$REPO" -B "$BUILD_DIR"
        -DBUILD_DESKTOP=ON -DLORAMESHER_SIM=ON -DCMAKE_BUILD_TYPE=Release
        -DLORAMESHER_WERROR=OFF
        -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++)
    if command -v ninja >/dev/null; then
        args+=(-G Ninja)
    fi
    if command -v ccache >/dev/null; then
        args+=(-DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache)
    fi
    if command -v mold >/dev/null; then
        args+=(-DCMAKE_EXE_LINKER_FLAGS=-fuse-ld=mold)
    elif command -v ld.lld >/dev/null; then
        args+=(-DCMAKE_EXE_LINKER_FLAGS=-fuse-ld=lld)
    fi
    if [[ -n "${LORAMESHER_SIM_CMAKE_ARGS:-}" ]]; then
        local extra
        read -ra extra <<<"$LORAMESHER_SIM_CMAKE_ARGS"
        args+=("${extra[@]}")
    fi
    local dep
    while read -r dep; do
        [[ -n "$dep" ]] && args+=("$dep")
    done < <(dependency_args)
    cmake "${args[@]}"
}

ensure_configured() {
    if [[ ! -f "$BUILD_DIR/CMakeCache.txt" ]]; then
        configure
    fi
}

build_targets() {
    ensure_configured
    cmake --build "$BUILD_DIR" --target "$@"
}

# Prints the seconds between two $EPOCHREALTIME values.
elapsed() {
    awk -v start="$1" -v end="$2" 'BEGIN { printf "%.2f", end - start }'
}

# Runs one suite with its output in <build>/results/<target>.log and prints
# "suite passed failed skipped seconds status".
run_one() {
    local suite="$1"
    local target
    target="$(target_of "$suite")"
    local exe="$BUILD_DIR/test/$target"
    local log="$BUILD_DIR/results/$target.log"
    local workdir="$BUILD_DIR/run/$target"
    mkdir -p "$BUILD_DIR/results" "$workdir"
    local start end status=ok
    start=$EPOCHREALTIME
    (cd "$workdir" &&
        LORAMESHER_TEST_LOG_DIR="${LORAMESHER_TEST_LOG_DIR:-$BUILD_DIR/test_logs/$target}" \
            "$exe" >"$log" 2>&1) || status="exit=$?"
    end=$EPOCHREALTIME
    local passed failed skipped
    passed="$(grep -oP '^\[  PASSED  \] \K[0-9]+' "$log" | tail -1 || true)"
    failed="$(grep -oP '^\[  FAILED  \] \K[0-9]+(?= tests?, listed below)' "$log" | tail -1 || true)"
    skipped="$(grep -oP '^\[  SKIPPED \] \K[0-9]+(?= tests?, listed below)' "$log" | tail -1 || true)"
    if ! grep -q '^\[==========\] .* ran\.' "$log"; then
        status="crashed"
    elif [[ "${failed:-0}" -gt 0 && "$status" == ok ]]; then
        status="failed"
    fi
    printf '%s %s %s %s %.2f %s\n' "$suite" "${passed:-0}" "${failed:-0}" "${skipped:-0}" \
        "$(elapsed "$start" "$end")" "$status"
}

run_all() {
    local jobs
    jobs="$(nproc)"
    if [[ "${1:-}" == "-j" ]]; then
        jobs="${2:?-j needs a number}"
    fi
    build_targets build_all_tests lmsim
    local summary="$BUILD_DIR/results/summary.txt"
    mkdir -p "$BUILD_DIR/results"
    local start end
    start=$EPOCHREALTIME
    list_suites | xargs -P "$jobs" -I{} bash "$REPO/scripts/sim.sh" _run_one {} | sort >"$summary"
    end=$EPOCHREALTIME
    printf '%-55s %6s %6s %7s %8s  %s\n' suite passed failed skipped seconds status
    awk '{ printf "%-55s %6s %6s %7s %8s  %s\n", $1, $2, $3, $4, $5, $6 }' "$summary"
    echo "logs: $BUILD_DIR/results"
    awk -v wall="$(elapsed "$start" "$end")" '
        { p += $2; f += $3; s += $4; if ($6 != "ok") bad++ }
        END { printf "total: %d passed, %d failed, %d skipped, %d suites not ok, %.1f s wall\n",
              p, f, s, bad, wall; exit bad > 0 }' "$summary"
}

main() {
    local cmd="${1:-}"
    shift || true
    case "$cmd" in
        build)
            local targets=() s
            for s in "$@"; do
                if [[ "$s" == lmsim ]]; then
                    targets+=(lmsim)
                    continue
                fi
                s="$(resolve_suite "$s")"
                targets+=("$(target_of "$s")")
            done
            if [[ ${#targets[@]} -eq 0 ]]; then
                targets=(build_all_tests lmsim)
            fi
            build_targets "${targets[@]}"
            ;;
        run)
            [[ $# -ge 1 ]] || die "run needs a scenario file"
            build_targets lmsim >&2
            exec "$BUILD_DIR/tools/lmsim/lmsim" "$@"
            ;;
        test)
            [[ $# -ge 1 ]] || die "test needs a suite"
            local suite target
            suite="$(resolve_suite "$1")"
            shift
            target="$(target_of "$suite")"
            build_targets "$target"
            mkdir -p "$BUILD_DIR/run/$target"
            cd "$BUILD_DIR/run/$target"
            LORAMESHER_TEST_LOG_DIR="${LORAMESHER_TEST_LOG_DIR:-$BUILD_DIR/test_logs/$target}" \
                exec "$BUILD_DIR/test/$target" "$@"
            ;;
        all) run_all "$@" ;;
        _run_one) run_one "$1" ;;
        _lmsim_path) echo "$BUILD_DIR/tools/lmsim/lmsim" ;;
        list) list_suites ;;
        configure) configure ;;
        clean) rm -rf "$BUILD_DIR" ;;
        -h | --help | help | "") usage ;;
        *) die "unknown command '$cmd' (see: scripts/sim.sh help)" ;;
    esac
}

main "$@"
