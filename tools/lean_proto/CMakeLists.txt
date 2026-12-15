# Protocol step functions compiled from Lean (C1: MeshProto.Export, C2:
# MeshProto.C2) and their simulation tests and scenarios. Opt-in:
# -DLORAMESHER_LEAN_PROTOCOLS=ON with the simulation profile;
# scripts/lean_proto.sh configures and runs it.
#
# The Lean project is built first with
# `lake build MeshProto.Export MeshProto.C2.Abi` on any platform: Lake writes
# the C of every module to <project>/.lake/build/ir and that C is platform
# independent. This file compiles the C of the exported modules and links it
# to the Lean runtime of a Linux toolchain of the same Lean version
# (libleanshared.so, which carries its own C++ runtime).

enable_language(C)

set(LORAMESHER_LEAN_PROJECT_DIR "" CACHE PATH
    "Lean project whose .lake/build/ir holds the C of MeshProto.Export and MeshProto.C2")
set(LORAMESHER_LEAN_PREFIX "" CACHE PATH
    "Lean toolchain prefix (lean --print-prefix); found with lean on PATH when empty")
set(LORAMESHER_LEAN_C1_MODULE_INIT "initialize_MeshSpec_MeshProto_Export_Abi" CACHE STRING
    "Initialiser of the Lean module MeshProto.Export.Abi (initialize_<package>_<module>)")
set(LORAMESHER_LEAN_C2_MODULE_INIT "initialize_MeshSpec_MeshProto_C2_Abi" CACHE STRING
    "Initialiser of the Lean module MeshProto.C2.Abi (initialize_<package>_<module>)")

if(NOT LORAMESHER_LEAN_PROJECT_DIR)
    message(FATAL_ERROR "LORAMESHER_LEAN_PROTOCOLS needs LORAMESHER_LEAN_PROJECT_DIR")
endif()

if(NOT LORAMESHER_LEAN_PREFIX)
    find_program(LORAMESHER_LEAN_EXECUTABLE lean HINTS "$ENV{HOME}/.elan/bin")
    if(NOT LORAMESHER_LEAN_EXECUTABLE)
        message(FATAL_ERROR "lean not found: set LORAMESHER_LEAN_PREFIX")
    endif()
    execute_process(
        COMMAND "${LORAMESHER_LEAN_EXECUTABLE}" --print-prefix
        WORKING_DIRECTORY "${LORAMESHER_LEAN_PROJECT_DIR}"
        OUTPUT_VARIABLE LEAN_PREFIX_FOUND
        OUTPUT_STRIP_TRAILING_WHITESPACE
        COMMAND_ERROR_IS_FATAL ANY)
    set(LORAMESHER_LEAN_PREFIX "${LEAN_PREFIX_FOUND}" CACHE PATH "" FORCE)
endif()
message(STATUS "Lean toolchain: ${LORAMESHER_LEAN_PREFIX}")

set(LEAN_IR_DIR "${LORAMESHER_LEAN_PROJECT_DIR}/.lake/build/ir")
# MeshProto.Export.Abi, MeshProto.C2.Abi and the modules they import (core
# Lean besides these)
set(LEAN_SOURCES
    "${LEAN_IR_DIR}/MeshProto/Patterns/Prime.c"
    "${LEAN_IR_DIR}/MeshProto/Patterns/PolyRoots.c"
    "${LEAN_IR_DIR}/MeshProto/Patterns/PolyOps.c"
    "${LEAN_IR_DIR}/MeshProto/Patterns/Generic.c"
    "${LEAN_IR_DIR}/MeshProto/Patterns/Poly.c"
    "${LEAN_IR_DIR}/MeshProto/Export/C1.c"
    "${LEAN_IR_DIR}/MeshProto/Export/Abi.c"
    "${LEAN_IR_DIR}/MeshProto/C2/Algo.c"
    "${LEAN_IR_DIR}/MeshProto/C2/Abi.c")
foreach(source ${LEAN_SOURCES})
    if(NOT EXISTS "${source}")
        message(FATAL_ERROR "${source} missing: run `lake build MeshProto.Export "
                            "MeshProto.C2.Abi` in ${LORAMESHER_LEAN_PROJECT_DIR}")
    endif()
endforeach()
# Same flags as `leanc --print-cflags`; Lean's generated C is not warning clean
set_source_files_properties(${LEAN_SOURCES} PROPERTIES
    LANGUAGE C
    COMPILE_OPTIONS "-w;-fstack-clash-protection;-ffp-contract=off;-fvisibility=hidden")

add_library(lean_proto STATIC
    ${LEAN_SOURCES}
    lean_runtime.cpp
    lean_c1.cpp
    lean_c2.cpp
    c1_node.cpp
    c2_node.cpp
    c1_scenario.cpp
    network_scenario.cpp
    sim_designs.cpp)
target_include_directories(lean_proto PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${PROJECT_SOURCE_DIR}/test)
target_include_directories(lean_proto SYSTEM PUBLIC "${LORAMESHER_LEAN_PREFIX}/include")
target_compile_definitions(lean_proto PRIVATE
    LORAMESHER_LEAN_C1_MODULE_INIT=${LORAMESHER_LEAN_C1_MODULE_INIT}
    LORAMESHER_LEAN_C2_MODULE_INIT=${LORAMESHER_LEAN_C2_MODULE_INIT})
# libleanshared.so also exports LLVM libunwind's _Unwind_* functions. Linking
# libgcc_s first puts it before libleanshared in the search order, so C++
# exceptions of this program (thrown on fiber stacks too) keep using the
# unwinder that libstdc++ is built for.
target_link_libraries(lean_proto PUBLIC
    loramesher_lib
    gtest
    gmock
    "-Wl,--push-state,--no-as-needed"
    gcc_s
    "-Wl,--pop-state"
    "${LORAMESHER_LEAN_PREFIX}/lib/lean/libleanshared.so")

add_executable(lean_proto_tests c1_test.cpp c2_test.cpp)
target_compile_definitions(lean_proto_tests PRIVATE
    LORAMESHER_LEAN_C1_VECTORS="${CMAKE_CURRENT_SOURCE_DIR}/c1_vectors.txt"
    LORAMESHER_LEAN_C2_VECTORS="${CMAKE_CURRENT_SOURCE_DIR}/c2_vectors.txt")
target_link_libraries(lean_proto_tests PRIVATE lean_proto gtest_main)
set_target_properties(lean_proto_tests PROPERTIES
    BUILD_RPATH "${LORAMESHER_LEAN_PREFIX}/lib/lean")

# The measured scenarios (scripts/lean_sim_c1c2.sh runs them)
add_executable(lean_proto_scenarios sim_scenarios_main.cpp)
target_link_libraries(lean_proto_scenarios PRIVATE lean_proto)
set_target_properties(lean_proto_scenarios PROPERTIES
    BUILD_RPATH "${LORAMESHER_LEAN_PREFIX}/lib/lean")
