#!/usr/bin/env bash
# Test runner with tiers.
#
# Usage, from anywhere inside the repository:
#   scripts/lmtest.sh smoke                 3 suites, before a commit
#   scripts/lmtest.sh fast                  every suite except the 5 heavy ones, before a push
#   scripts/lmtest.sh full                  every suite
#   scripts/lmtest.sh <suite path>...       the named suites, as "pio test --list-tests" prints them
#   scripts/lmtest.sh <tier or suites> -- <arguments for every test program>
#   scripts/lmtest.sh --list <tier>         print the suites of a tier and stop
#
# Each suite is built once with PlatformIO, one build at a time, and its program is
# copied out of the build folder. The copies are then run directly, each pinned to one
# core, LM_JOBS at a time, while the remaining suites build. The two longest suites are
# split in LM_SHARDS processes with GoogleTest's own sharding. Results are read from
# the exit code and the output of every program. Logs of the last run are in
# .pio/lmtest/last, and so are the programs of the suites that failed.
#
# Exit code: 0 when every suite built and every case passed, 1 otherwise, 2 on a usage
# error.
#
# Environment:
#   LM_ENV      PlatformIO environment, default test_native (sanitizers on, and the
#               compiler cache is shared with every other checkout on the machine)
#   LM_JOBS     test programs running at the same time, default 4 or the core count
#   LM_SHARDS   processes per long suite, default 4, 1 turns sharding off
#   LM_TIMEOUT  seconds one test program may run, default 3600
#   LM_OUT      folder for programs and results, default .pio/lmtest
#   PIO         the pio command, default pio on PATH or ~/.platformio/penv/bin/pio
set -u

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
cd "$ROOT" || exit 2

S=protocols/lora_mesh/services
SMOKE="$S/test_integration $S/test_unit_network_coverage $S/test_routing_unit"
# Longest first: this is also the order in which they are built and started.
HEAVY="$S/test_node_reboot $S/test_routing $S/test_network_stress $S/test_routing_nm_merge $S/test_tdma"
SHARDED="$S/test_node_reboot $S/test_routing"

usage() { sed -n '2,/^set -u/p' "${BASH_SOURCE[0]}" | sed -e '$d' -e 's/^# \{0,1\}//'; }

# Every folder under test/ whose name starts with test_ and that holds sources.
all_suites() {
    find test -type d -name 'test_*' | sed 's|^test/||' | sort | while read -r d; do
        ls "test/$d"/*.cpp >/dev/null 2>&1 && echo "$d"
    done
}

contains() { case " $1 " in *" $2 "*) return 0 ;; *) return 1 ;; esac; }

tier_suites() {
    local s
    case "$1" in
        smoke) printf '%s\n' $SMOKE ;;
        fast) all_suites | while read -r s; do contains "$HEAVY" "$s" || echo "$s"; done ;;
        full) all_suites ;;
        *) return 1 ;;
    esac
    return 0
}

LIST_ONLY=0
if [ "${1:-}" = "--list" ]; then LIST_ONLY=1; shift; fi
case "${1:-}" in -h | --help | "") usage; [ -n "${1:-}" ] && exit 0 || exit 2 ;; esac

REQUESTED=""
PROGRAM_ARGS=()
while [ $# -gt 0 ]; do
    if [ "$1" = "--" ]; then shift; PROGRAM_ARGS=("$@"); break; fi
    if more=$(tier_suites "$1"); then
        REQUESTED="$REQUESTED $more"
    elif ls "test/${1#test/}"/*.cpp >/dev/null 2>&1; then
        REQUESTED="$REQUESTED ${1#test/}"
    else
        echo "lmtest: '$1' is not a tier (smoke, fast, full) and not a suite under test/" >&2
        exit 2
    fi
    shift
done

# Heavy suites first, each suite once.
REQUESTED=$(echo $REQUESTED)
SUITES=""
for s in $HEAVY; do contains "$REQUESTED" "$s" && SUITES="$SUITES $s"; done
for s in $REQUESTED; do contains "$SUITES" "$s" || SUITES="$SUITES $s"; done

if [ "$LIST_ONLY" = 1 ]; then printf '%s\n' $SUITES; exit 0; fi

ENV_NAME=${LM_ENV:-test_native}
SHARDS=${LM_SHARDS:-4}
TIMEOUT=${LM_TIMEOUT:-3600}
OUT=${LM_OUT:-$ROOT/.pio/lmtest}
BUILD_DIR=${PLATFORMIO_BUILD_DIR:-$ROOT/.pio/build}
NPROC=$(nproc 2>/dev/null || echo 1)
JOBS=${LM_JOBS:-$((NPROC < 4 ? NPROC : 4))}
PIO=${PIO:-$(command -v pio || echo "$HOME/.platformio/penv/bin/pio")}
if ! command -v "$PIO" >/dev/null 2>&1; then
    echo "lmtest: PlatformIO not found, set PIO to the pio command" >&2
    exit 2
fi

export LORAMESHER_TEST_SEED=${LORAMESHER_TEST_SEED:-42}
export GTEST_COLOR=no
# The same sanitizer settings PlatformIO gives a program it runs itself.
export LSAN_OPTIONS=${LSAN_OPTIONS:-suppressions=$ROOT/lsan.supp}
export ASAN_OPTIONS=${ASAN_OPTIONS:-detect_leaks=1:halt_on_error=0:exitcode=1}
# Coverage data of the profile environment: one file per program run, named after it,
# unless the caller chose a file.
PROFILE_DIR=""
if [ "$ENV_NAME" = test_native_profile ] && [ -z "${LLVM_PROFILE_FILE:-}" ]; then
    PROFILE_DIR=$ROOT/.pio/coverage
    mkdir -p "$PROFILE_DIR"
fi

# Cores this process may use. Without taskset the programs run unpinned.
CORES=()
if command -v taskset >/dev/null 2>&1; then
    allowed=$(taskset -cp $$ 2>/dev/null | sed 's/.*: *//')
    for range in ${allowed//,/ }; do
        for ((c = ${range%-*}; c <= ${range#*-}; c++)); do CORES+=("$c"); done
    done
fi
[ ${#CORES[@]} -eq 0 ] && echo "lmtest: taskset not available, test programs run unpinned"
LIMIT=()
command -v timeout >/dev/null 2>&1 && LIMIT=(timeout "$TIMEOUT")

# One folder per invocation. Folders of earlier invocations that have ended are removed.
mkdir -p "$OUT" "$ROOT/.pio"
HAVE_FLOCK=0
command -v flock >/dev/null 2>&1 && HAVE_FLOCK=1
for old in "$OUT"/run.*; do
    [ -d "$old" ] || continue
    if [ $HAVE_FLOCK = 0 ] || flock -n "$old/.lock" true 2>/dev/null; then rm -rf "$old"; fi
done
RUN=$OUT/run.$$
mkdir -p "$RUN/bin" "$RUN/res" "$RUN/work"
if [ $HAVE_FLOCK = 1 ]; then exec 9>"$RUN/.lock" && flock 9; fi
ln -sfn "run.$$" "$OUT/last"

# Builds one suite and keeps its program. The lock makes sure a second runner in this
# checkout waits: every suite build writes the same program path.
build_suite() {
    local suite=$1 name=$2
    (
        [ $HAVE_FLOCK = 1 ] && flock 8
        rm -f "$BUILD_DIR/$ENV_NAME/program"
        "$PIO" test -e "$ENV_NAME" -f "$suite" --without-testing >"$RUN/res/$name.build.log" 2>&1 || exit 1
        cp "$BUILD_DIR/$ENV_NAME/program" "$RUN/bin/$name"
    ) 8>"$ROOT/.pio/lmtest.build.lock" 9>&-
}

# Runs one program, or one shard of it, in its own folder with its own log folder.
run_one() {
    local name=$1 shard=$2 core=$3 id=$1 rc start=$SECONDS
    local -a pin=()
    [ -n "$shard" ] && id=$name.shard$shard
    [ -n "$core" ] && pin=(taskset -c "$core")
    mkdir -p "$RUN/work/$id/logs"
    cd "$RUN/work/$id" || exit 1
    export LORAMESHER_TEST_LOG_DIR=$RUN/work/$id/logs
    if [ -n "$shard" ]; then export GTEST_TOTAL_SHARDS=$SHARDS GTEST_SHARD_INDEX=$shard; fi
    [ -n "$PROFILE_DIR" ] && export LLVM_PROFILE_FILE=$PROFILE_DIR/$id-%p.profraw
    ${pin[@]+"${pin[@]}"} ${LIMIT[@]+"${LIMIT[@]}"} "$RUN/bin/$name" ${PROGRAM_ARGS[@]+"${PROGRAM_ARGS[@]}"} \
        >"$RUN/res/$id.log" 2>&1 9>&-
    rc=$?
    echo "$rc $((SECONDS - start))" >"$RUN/res/$id.rc"
}

SLOT_PID=()
PENDING=()

core_of_slot() {
    local n=${#CORES[@]}
    [ "$n" -eq 0 ] && return
    if [ "$JOBS" -le "$n" ]; then echo "${CORES[$(($1 * n / JOBS))]}"; else echo "${CORES[$(($1 % n))]}"; fi
}

# Frees the slots of ended programs and starts waiting ones in the free slots.
fill_slots() {
    local i item
    for ((i = 0; i < JOBS; i++)); do
        if [ -n "${SLOT_PID[i]:-}" ] && ! kill -0 "${SLOT_PID[i]}" 2>/dev/null; then
            wait "${SLOT_PID[i]}" 2>/dev/null
            SLOT_PID[i]=
        fi
        if [ -z "${SLOT_PID[i]:-}" ] && [ ${#PENDING[@]} -gt 0 ]; then
            item=${PENDING[0]}
            PENDING=("${PENDING[@]:1}")
            run_one "${item%|*}" "${item#*|}" "$(core_of_slot "$i")" &
            SLOT_PID[i]=$!
        fi
    done
}

slots_busy() {
    local i
    for ((i = 0; i < JOBS; i++)); do [ -n "${SLOT_PID[i]:-}" ] && return 0; done
    return 1
}

stop_all() {
    local pid
    for pid in $(jobs -p); do
        pkill -TERM -P "$pid" 2>/dev/null
        kill "$pid" 2>/dev/null
    done
    exit 130
}
trap stop_all INT TERM

echo "lmtest: $(echo $SUITES | wc -w) suites, environment $ENV_NAME, $JOBS at a time, results in $OUT/last"

BUILT=""
BUILD_FAILED=""
for suite in $SUITES; do
    name=${suite//\//_}
    t0=$SECONDS
    if build_suite "$suite" "$name"; then
        echo "  built   $suite ($((SECONDS - t0)) s)"
        BUILT="$BUILT $suite"
        if [ "$SHARDS" -gt 1 ] && contains "$SHARDED" "$suite"; then
            for ((k = 0; k < SHARDS; k++)); do PENDING+=("$name|$k"); done
        else
            PENDING+=("$name|")
        fi
    else
        echo "  BUILD FAILED $suite (see $OUT/last/res/$name.build.log)"
        BUILD_FAILED="$BUILD_FAILED $suite"
    fi
    fill_slots
done
BUILD_SECONDS=$SECONDS

while [ ${#PENDING[@]} -gt 0 ] || slots_busy; do
    fill_slots
    slots_busy && wait -n 2>/dev/null
done

# Results. A run counts as good only when the program ended with exit code 0, printed
# the end of the GoogleTest run, and every case it announced has a result line.
: >"$RUN/cases.tsv"
TOTAL_PASS=0 TOTAL_FAIL=0 TOTAL_SKIP=0 BAD=""
printf '\n%-58s %7s %7s %7s %6s\n' suite passed failed skipped "time s"
for suite in $BUILT; do
    name=${suite//\//_}
    pass=0 fail=0 skip=0 seconds=0 problems=""
    for rcfile in "$RUN/res/$name.rc" "$RUN/res/$name".shard*.rc; do
        [ -f "$rcfile" ] || continue
        log=${rcfile%.rc}.log
        read -r rc elapsed <"$rcfile"
        counts=$(awk -v suite="$suite" -v cases="$RUN/cases.tsv" '
            { sub(/\r$/, "") }
            /^\[       OK \] .* \([0-9]+ ms\)$/ { ok++; print suite "\t" $4 "\tpassed" >> cases }
            /^\[  FAILED  \] .* \([0-9]+ ms\)$/ { bad++; sub(/,$/, "", $4); print suite "\t" $4 "\tfailed" >> cases }
            /^\[  SKIPPED \] .* \([0-9]+ ms\)$/ { skipped++; print suite "\t" $4 "\tskipped" >> cases }
            /^\[==========\] [0-9]+ tests? from [0-9]+ test suites? ran\./ { announced = $2 }
            END { print ok + 0, bad + 0, skipped + 0, (announced == "" ? -1 : announced) }' "$log")
        read -r ok bad skipped announced <<<"$counts"
        pass=$((pass + ok)) fail=$((fail + bad)) skip=$((skip + skipped))
        [ "$elapsed" -gt "$seconds" ] && seconds=$elapsed
        where=$(basename "$log")
        if [ "$rc" = 124 ]; then problems="$problems $where: stopped after $TIMEOUT s;"
        elif [ "$announced" = -1 ]; then problems="$problems $where: ended early with exit code $rc;"
        elif [ $((ok + bad + skipped)) -ne "$announced" ]; then problems="$problems $where: $announced cases ran but $((ok + bad + skipped)) results found;"
        elif [ "$rc" != 0 ] && [ "$bad" = 0 ]; then problems="$problems $where: exit code $rc with no failed case;"
        fi
    done
    [ $((pass + fail + skip)) -eq 0 ] && [ -z "$problems" ] && [ ${#PROGRAM_ARGS[@]} -eq 0 ] && problems=" no case ran;"
    printf '%-58s %7d %7d %7d %6d\n' "$suite" "$pass" "$fail" "$skip" "$seconds"
    TOTAL_PASS=$((TOTAL_PASS + pass)) TOTAL_FAIL=$((TOTAL_FAIL + fail)) TOTAL_SKIP=$((TOTAL_SKIP + skip))
    if [ -n "$problems" ]; then BAD="$BAD\n  $suite:$problems"; fi
    # The program of a suite with a failure stays, to run it again by hand.
    if [ -z "$problems" ] && [ "$fail" -eq 0 ]; then rm -f "$RUN/bin/$name"; fi
done
printf '%-58s %7d %7d %7d\n' total "$TOTAL_PASS" "$TOTAL_FAIL" "$TOTAL_SKIP"
echo "cases: $((TOTAL_PASS + TOTAL_FAIL + TOTAL_SKIP)), build phase $BUILD_SECONDS s, all $SECONDS s"

STATUS=0
if [ "$TOTAL_FAIL" -gt 0 ]; then
    echo "FAILED CASES:"
    awk -F'\t' '$3 == "failed" { print "  " $1 "  " $2 }' "$RUN/cases.tsv"
    STATUS=1
fi
if [ -n "$BAD" ]; then echo -e "PROGRAMS WITH A PROBLEM (logs in $OUT/last/res):$BAD"; STATUS=1; fi
if [ -n "$BUILD_FAILED" ]; then echo "BUILD FAILED:$BUILD_FAILED"; STATUS=1; fi
[ $STATUS = 0 ] && echo "RESULT: passed" || echo "RESULT: FAILED"
exit $STATUS
