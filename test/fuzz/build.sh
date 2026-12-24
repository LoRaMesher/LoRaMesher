#!/usr/bin/env bash
# Builds the library and the robustness harnesses with clang, libFuzzer,
# AddressSanitizer and UndefinedBehaviorSanitizer.
#
# Usage: test/fuzz/build.sh <out-dir> [deps-dir]
#   out-dir   receives obj/, liblm.a, libgtest.a and bin/<harness>
#   deps-dir  holds RadioLib/ and googletest/ as PlatformIO downloads them.
#             Default: <repo>/.pio/libdeps/test_native_profile
#             (created by: pio pkg install -e test_native_profile)
# Environment: CXX (default clang++), JOBS (default: number of processors).
# ccache is used when it is installed.
set -euo pipefail

HERE=$(cd "$(dirname "$0")" && pwd)
REPO=$(cd "$HERE/../.." && pwd)
OUT=${1:?usage: build.sh <out-dir> [deps-dir]}
DEPS=${2:-$REPO/.pio/libdeps/test_native_profile}
CXX=${CXX:-clang++}
JOBS=${JOBS:-$(nproc)}
LAUNCHER=""
if command -v ccache > /dev/null; then LAUNCHER="ccache"; fi

GT=$DEPS/googletest
for d in "$DEPS/RadioLib/src" "$GT/googletest/include" "$GT/googlemock/include"; do
    [ -d "$d" ] || { echo "missing $d (run: pio pkg install -e test_native_profile)"; exit 2; }
done

mkdir -p "$OUT/obj" "$OUT/bin"
OUT=$(cd "$OUT" && pwd)

SAN="-fsanitize=address,undefined -fno-sanitize=vptr -fno-sanitize-recover=undefined"
INC="-I$REPO/src -isystem $DEPS/RadioLib/src -isystem $GT/googletest/include -isystem $GT/googlemock/include"
FLAGS="-std=gnu++20 -O1 -g -fno-omit-frame-pointer -DDEBUG ${EXTRA_DEFS:-} $INC"

# Library: every source file of src/, instrumented for the fuzzer.
export LM_COMPILE="$LAUNCHER $CXX $FLAGS -fsanitize=fuzzer-no-link $SAN"
export LM_OBJ="$OUT/obj"
cd "$REPO/src"
find . -name '*.cpp' | sort | xargs -P "$JOBS" -I{} bash -c '
    o="$LM_OBJ/$(echo "{}" | sed "s#^\./##; s#/#__#g; s#\.cpp\$#.o#")"
    $LM_COMPILE -c "{}" -o "$o" || { echo "FAILED {}"; exit 255; }'
rm -f "$OUT/liblm.a"
ar rcs "$OUT/liblm.a" "$OUT"/obj/*.o
echo "built liblm.a from $(find "$OUT/obj" -name '*.o' | wc -l) objects"

# GoogleTest and GoogleMock: the native radio and hardware mocks of src/ use them.
$LAUNCHER $CXX -std=gnu++20 -O1 -g -fsanitize=address -isystem "$GT/googletest/include" \
    -isystem "$GT/googlemock/include" -I"$GT/googletest" \
    -c "$GT/googletest/src/gtest-all.cc" -o "$OUT/gtest-all.o" &
$LAUNCHER $CXX -std=gnu++20 -O1 -g -fsanitize=address -isystem "$GT/googletest/include" \
    -isystem "$GT/googlemock/include" -I"$GT/googlemock" \
    -c "$GT/googlemock/src/gmock-all.cc" -o "$OUT/gmock-all.o" &
wait
rm -f "$OUT/libgtest.a"
ar rcs "$OUT/libgtest.a" "$OUT/gtest-all.o" "$OUT/gmock-all.o"

# Harnesses. Each line: <binary name> <source> <defines>
LINK="$CXX $FLAGS -fsanitize=fuzzer $SAN"
LIBS="$OUT/liblm.a $OUT/libgtest.a -lpthread"
{
    for c in base data_msg broadcast group join_request join_response nm_claim \
        routing_table slot_request slot_allocation sync_beacon ping_pong ack; do
        echo "fuzz_codec_$c fuzz_codec.cpp -DCODEC=$c"
    done
    echo "fuzz_codec_snapshot fuzz_codec.cpp -DCODEC=snapshot -DMAXLEN=8192"
    echo "fuzz_codec_resume fuzz_codec.cpp -DCODEC=resume -DMAXLEN=8192"
    echo "fuzz_rx_seq fuzz_rx.cpp"
    echo "fuzz_rx_single fuzz_rx.cpp -DSINGLE_FRAME"
    echo "fuzz_restore fuzz_rx.cpp -DRESTORE"
} > "$OUT/harnesses.txt"
export LM_LINK="$LINK" LM_LIBS="$LIBS" LM_BIN="$OUT/bin" LM_HERE="$HERE"
xargs -P "$JOBS" -L 1 bash -c '
    name=$0; src=$1; shift
    $LM_LINK "$@" "$LM_HERE/$src" $LM_LIBS -o "$LM_BIN/$name" || { echo "FAILED $name"; exit 255; }' \
    < "$OUT/harnesses.txt"

# Seed generator for local fuzzing (not a fuzz target, so no fuzzer driver).
$CXX $FLAGS -fsanitize=fuzzer-no-link $SAN "$HERE/gen_seeds.cpp" $LIBS -o "$OUT/bin/gen_seeds"

echo "built $(awk '{print $1}' "$OUT/harnesses.txt" | wc -l) harnesses in $OUT/bin"
