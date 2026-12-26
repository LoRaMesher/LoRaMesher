# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Project Overview

LoRaMesher is a C++20 library implementing a distance-vector routing protocol for LoRa mesh networks. It uses RadioLib for low-level radio communication and FreeRTOS for task scheduling. The library supports both ESP32 and desktop environments for testing.

## Build System & Commands

### How to run tests

All tests run on the host, no hardware is needed. Work from a copy of the repository on
the Linux filesystem, not on `/mnt/<drive>`.

| When | Command | What runs |
|---|---|---|
| Before a commit | `scripts/lmtest.sh smoke` | 3 suites, about 430 cases |
| Before a push | `scripts/lmtest.sh fast` | 23 suites, about 2,000 cases |
| Full regression | push, GitHub runs it on every push | 28 suites, about 2,200 cases |
| One suite | `scripts/lmtest.sh protocols/lora_mesh/services/test_routing` | that suite |
| One case | `scripts/lmtest.sh <suite> -- --gtest_filter='Fixture.Case'` | that case |
| Everything, locally | `LM_JOBS=8 scripts/lmtest.sh full` | only when someone asks for it |

The runner builds each suite once, runs the test programs side by side, each on one
core, and prints one table. It ends with exit code 0 only when every suite built and
every case passed. Suite names are the ones `pio test --list-tests` prints.

Times measured on a 12 core machine that was busy with other work: smoke about half a
minute, fast and full about 3 minutes, when the compiler cache already holds the
objects. The first run on a machine compiles every test file and took 25 minutes for
the full tier.

What each tier leaves out:

- **smoke** runs `test_integration`, `test_unit_network_coverage` and
  `test_routing_unit`. It covers about 60% of the lines of `src/`. It is a quick check
  that nothing obvious broke, not proof that a change is right.
- **fast** leaves out the 5 heavy suites: `test_node_reboot`, `test_routing`,
  `test_network_stress`, `test_routing_nm_merge` and `test_tdma`. It covers 85.5% of the
  lines of `src/`, the full set covers 87.3%. The heavy suites add little line coverage,
  but they are where the behaviour of several nodes together is proven. If you changed
  the test files of a heavy suite, run that suite by name as well.
- **full** leaves nothing out. GitHub runs it in about 9 minutes, with coverage.

Rules:

- The runner uses the environment `test_native`. It has the address and undefined
  behaviour sanitizers on, and its compiled objects are shared by ccache with every
  other checkout on the machine. Do not set `CCACHE_DIR`, and do not use
  `test_native_profile` for local runs: its objects are never shared.
- One build at a time per checkout. The runner takes care of this for itself. Do not
  start `pio test` or `pio run` in a checkout while the runner works there.
- When you run a test program directly, judge it by its exit code: 0 means every case
  passed, anything else means a failure. Lines that start with `[  FAILED  ]` name the
  cases. Do not conclude from the last lines of the output.
- To repeat a failure from GitHub, run the same suite with
  `LORAMESHER_TEST_SEED=<seed printed by the failure>` and a `--gtest_filter` on the
  case.
- Do not edit sources while a build is running.

Results of the last run are in `.pio/lmtest/last/`: one log per test program under
`res/`, the log files of the cases under `work/`, and the programs of the suites that
failed under `bin/`. `scripts/lmtest.sh --help` lists the settings (`LM_JOBS`,
`LM_SHARDS`, `LM_ENV`, `LM_TIMEOUT`).

#### Without the runner

```bash
# Build one suite without running it
pio test -e test_native -f "protocols/lora_mesh/services/test_routing" --without-testing

# Run the cases you want. Send the output to a file, then look at the exit code.
.pio/build/test_native/program --gtest_filter='GroupAckTests.*' > run.log 2>&1; echo "exit code $?"
```

- `-f` matches the suite path, `--gtest_filter` matches GoogleTest names.
- Every suite build writes the same file `.pio/build/test_native/program`. Copy it
  before you build another suite if a run still uses it.
- A pipe into `grep` holds output back and loses it when the run is stopped. Write to a
  file.
- `pio test -e test_native -v` runs every suite one after another. It is slow, use the
  runner.

### ESP32 Compilation Check

```bash
pio run -e esp32
```

Compiles the library for ESP32 and links it with `examples/simple_example/src/main.cpp`,
which provides `setup()`/`loop()` (the root project has no sketch of its own). It exits 0
only when the library and that example compile and every symbol resolves, and catches
errors in Arduino/RadioLib-specific code paths.

### Build without C++ exceptions

The library has no `throw`, `try` or `catch` of its own and must keep compiling with
`-fno-exceptions`, the default of ESP-IDF. Report an error with a `Result`, an empty
`std::optional` or a null pointer. The one guarded exception is the logger, which
shields itself from a throwing log handler under `#if LORAMESHER_HAS_EXCEPTIONS`.

```bash
pio run -e esp32_no_exceptions                                # library and simple example, ESP32
LM_ENV=test_native_no_exceptions scripts/lmtest.sh fast       # host suites built without exceptions
```

In that host environment the mock RTOS cannot unwind a deleted task out of `delay()`:
`delay()` returns at once and the task function ends at its next
`ShouldStopOrPause()` test. A test task that sleeps in `delay()` must test it after
the call. Do not use `EXPECT_NO_THROW` or `EXPECT_THROW` for library calls: both
expand to `try` and do not compile there, and the library does not throw. A test
of a test double that needs `try` goes inside `#if LORAMESHER_HAS_EXCEPTIONS`.

### CMake (Desktop Testing)
```bash
mkdir build && cd build
cmake .. -DBUILD_DESKTOP=ON
cmake --build . --target loramesher_lib     # Build library only
cmake --build . --target build_all_tests   # Build all tests
cmake --build . --target run_all_tests     # Build and run tests
ctest                                       # Alternative test runner
```

## Architecture Overview

### Core Components
- **LoraMesher**: Main API entry point using Builder pattern
- **ProtocolManager**: Manages different communication protocols
- **HardwareManager**: Hardware abstraction layer for different platforms
- **RTOS Layer**: Task management and synchronization

### Protocol Stack
- **LoRaMeshProtocol**: Main mesh networking protocol with discovery, joining, and routing
- **Message System**: Type-safe message handling with headers and payloads

### State Machine
The mesh protocol operates in 7 states:
1. **Initialization**: System startup
2. **Discovery**: Network detection or creation
3. **Joining**: Connection to existing network
4. **Normal Operation**: Data transmission/reception
5. **Network Manager**: Special coordination role  
6. **Fault Recovery**: Connection loss handling
7. **NM Election**: Running for network manager after the fault recovery backoff

### Hardware Abstraction
- **RadioLib Integration**: SX126x, SX127x series support
- **Platform Support**: ESP32 (Arduino/ESP-IDF) and native desktop
- **Mock Interfaces**: Full testing framework with hardware mocks

## Key Directories

- `src/`: Main library source code
  - `protocols/`: Network protocols and services
  - `hardware/`: Platform abstraction layer
  - `types/`: Message types, configurations, error codes
  - `os/`: RTOS abstraction
- `test/`: Comprehensive test suite with unit and integration tests
- `examples/`: Usage examples
- `docs/`: Technical documentation and protocol diagrams

## Coding Standards

Follows Google C++ Style Guide with specific conventions:
- **C++20 standard required**
- **4 spaces indentation, 80 char line limit** (`.clang-format`)
- **PascalCase**: Classes and functions
- **UPPER_CASE**: Constants and enums
- **trailing underscore**: Private members (`config_`)
- **Doxygen comments** for public APIs
- **RAII principles** with smart pointers
- **Code organization**: keep related code together; place new functions near the code that uses them, and reserve the start of a file for its general setup (includes, construction, destruction)

When adding or modifying comments in code, keep them generic and describe *what* the code does, not *why* a specific change was made. Do not reference bug fixes, issues, or past problems in comments. Only add comments where the logic is not self-evident; do not comment self-explanatory code.

## Platform Differences

The codebase conditionally compiles for different platforms:
- **ESP32**: Uses Arduino framework, FreeRTOS, RadioLib hardware drivers
- **Desktop**: Uses mocked hardware, native threading, for testing only
- Build flags automatically set via `scripts/extra_script.py`

## Testing Framework

Uses GoogleTest with comprehensive coverage:
- **Unit tests**: Individual component testing
- **Integration tests**: Protocol interaction testing  
- **Hardware mocks**: Full radio and RTOS simulation
- **Network simulation**: Multi-node mesh testing framework
- **PlatformIO Native Tests**: see "How to run tests" above

## Documentation

Update these files when protocol or library behavior changes:
- **PROTOCOL_SPEC.md**: Protocol specifications and message formats
- **README.md**: User-facing documentation and API usage

### PROTOCOL_SPEC.md Guidelines
- Do not add version labels like `(v1.2)` or `(New v1.3)` to section titles — all content is the current version
- Keep descriptions concise: state *what* the protocol does, not *why* a change was made
- Implemented features belong in Sections 1–9; planned/unimplemented features belong in Section 10
- Message wire formats must match the actual `*FieldsSize()` values in the corresponding header `.hpp` files
- When a planned feature (Section 10) is implemented, move it to the appropriate main section
- The message table in Section 7.3 must list ALL message types with correct total sizes
- Do not describe unimplemented mechanisms (e.g., ROUTE_POISON) in main sections — use Section 10

## Code Quality
- Do not apply quick fixes or patches
- If architecture is flawed, refactor it
- Write code a senior engineer would approve

## Test-First Workflow
- When adding a feature or fixing a bug, write the test that should fail against the current code first
- Run it and confirm it fails for the right reason — a test that passes accidentally proves nothing
- Only then implement the change, and re-run the test to confirm it passes
- Applies to both unit and integration tests; for the slow integration suite, narrow the `--filter` so the red→green cycle stays short

## Execution
- Use subagents only for large, independent pieces of work, such as a wide multi-file investigation. Otherwise work directly.

## Search Safety
- Do not rely on a single search
- Check: function calls, types, strings, imports, tests