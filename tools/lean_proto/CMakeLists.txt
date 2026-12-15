# Protocol step functions compiled from Lean (C1: MeshProto.Export, C2:
# MeshProto.C2, LSP: MeshProto.LSP, LSC: MeshProto.LSC) and their simulation
# tests and scenarios.
# Opt-in: -DLORAMESHER_LEAN_PROTOCOLS=ON with the simulation profile;
# scripts/lean_proto.sh configures and runs it.
#
# The Lean project is built first with
# `lake build MeshProto.Export MeshProto.C2.Abi MeshProto.LSP.Abi
# MeshProto.LSC.Abi` on any platform: Lake writes the C of every module to
# <project>/.lake/build/ir and
# that C is platform independent. This file compiles the C of the exported
# modules and of every project module they import, and links it to the Lean
# runtime of a Linux toolchain of the same Lean version (libleanshared.so,
# which carries its own C++ runtime and the core modules Init, Std, Lean).

enable_language(C)

set(LORAMESHER_LEAN_PROJECT_DIR "" CACHE PATH
    "Lean project whose .lake/build/ir holds the C of MeshProto.Export and MeshProto.C2")
set(LORAMESHER_LEAN_PREFIX "" CACHE PATH
    "Lean toolchain prefix (lean --print-prefix); found with lean on PATH when empty")
set(LORAMESHER_LEAN_C1_MODULE_INIT "initialize_MeshSpec_MeshProto_Export_Abi" CACHE STRING
    "Initialiser of the Lean module MeshProto.Export.Abi (initialize_<package>_<module>)")
set(LORAMESHER_LEAN_C2_MODULE_INIT "initialize_MeshSpec_MeshProto_C2_Abi" CACHE STRING
    "Initialiser of the Lean module MeshProto.C2.Abi (initialize_<package>_<module>)")
set(LORAMESHER_LEAN_LSP_MODULE_INIT "initialize_MeshSpec_MeshProto_LSP_Abi" CACHE STRING
    "Initialiser of the Lean module MeshProto.LSP.Abi (initialize_<package>_<module>)")
set(LORAMESHER_LEAN_LSC_MODULE_INIT "initialize_MeshSpec_MeshProto_LSC_Abi" CACHE STRING
    "Initialiser of the Lean module MeshProto.LSC.Abi (initialize_<package>_<module>)")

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

# The project modules that the exported modules import, transitively, read
# from the `import` lines of the Lean sources. Modules that are not files of
# the project (Init, Std, Lean) are in libleanshared.
function(lean_project_closure out_var)
    set(pending ${ARGN})
    set(done "")
    while(pending)
        list(POP_FRONT pending module)
        if(module IN_LIST done)
            continue()
        endif()
        string(REPLACE "." "/" relative "${module}")
        set(lean_file "${LORAMESHER_LEAN_PROJECT_DIR}/${relative}.lean")
        if(NOT EXISTS "${lean_file}")
            continue()
        endif()
        list(APPEND done "${module}")
        file(STRINGS "${lean_file}" import_lines REGEX "^import[ \t]")
        foreach(line ${import_lines})
            string(REGEX REPLACE "^import[ \t]+" "" names "${line}")
            string(REGEX MATCHALL "[A-Za-z0-9_.]+" names "${names}")
            list(APPEND pending ${names})
        endforeach()
    endwhile()
    set(${out_var} ${done} PARENT_SCOPE)
endfunction()

lean_project_closure(LEAN_MODULES
    MeshProto.Export.Abi MeshProto.C2.Abi MeshProto.LSP.Abi MeshProto.LSC.Abi)
list(SORT LEAN_MODULES)
list(LENGTH LEAN_MODULES LEAN_MODULE_COUNT)
message(STATUS "Lean modules compiled from C: ${LEAN_MODULE_COUNT}")
set(LEAN_SOURCES "")
foreach(module ${LEAN_MODULES})
    string(REPLACE "." "/" relative "${module}")
    set(source "${LEAN_IR_DIR}/${relative}.c")
    if(NOT EXISTS "${source}")
        message(FATAL_ERROR "${source} missing: run `lake build MeshProto.Export "
                            "MeshProto.C2.Abi MeshProto.LSP.Abi MeshProto.LSC.Abi` in "
                            "${LORAMESHER_LEAN_PROJECT_DIR}")
    endif()
    list(APPEND LEAN_SOURCES "${source}")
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
    lean_lsp.cpp
    lean_lsc.cpp
    c1_node.cpp
    c2_node.cpp
    lsp_node.cpp
    c1_scenario.cpp
    network_scenario.cpp
    sim_designs.cpp
    lsp_designs.cpp
    lsc_designs.cpp)
target_include_directories(lean_proto PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${PROJECT_SOURCE_DIR}/test)
target_include_directories(lean_proto SYSTEM PUBLIC "${LORAMESHER_LEAN_PREFIX}/include")
target_compile_definitions(lean_proto PRIVATE
    LORAMESHER_LEAN_C1_MODULE_INIT=${LORAMESHER_LEAN_C1_MODULE_INIT}
    LORAMESHER_LEAN_C2_MODULE_INIT=${LORAMESHER_LEAN_C2_MODULE_INIT}
    LORAMESHER_LEAN_LSP_MODULE_INIT=${LORAMESHER_LEAN_LSP_MODULE_INIT}
    LORAMESHER_LEAN_LSC_MODULE_INIT=${LORAMESHER_LEAN_LSC_MODULE_INIT})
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

add_executable(lean_proto_tests c1_test.cpp c2_test.cpp lsp_test.cpp lsc_test.cpp)
target_compile_definitions(lean_proto_tests PRIVATE
    LORAMESHER_LEAN_C1_VECTORS="${CMAKE_CURRENT_SOURCE_DIR}/c1_vectors.txt"
    LORAMESHER_LEAN_C2_VECTORS="${CMAKE_CURRENT_SOURCE_DIR}/c2_vectors.txt"
    LORAMESHER_LEAN_LSP_VECTORS="${CMAKE_CURRENT_SOURCE_DIR}/lsp_vectors.txt"
    LORAMESHER_LEAN_LSC_VECTORS="${CMAKE_CURRENT_SOURCE_DIR}/lsc_vectors.txt")
target_link_libraries(lean_proto_tests PRIVATE lean_proto gtest_main)
set_target_properties(lean_proto_tests PROPERTIES
    BUILD_RPATH "${LORAMESHER_LEAN_PREFIX}/lib/lean")

# The measured scenarios (scripts/lean_sim_c1c2.sh, scripts/lean_sim_lsp.sh and
# scripts/lean_sim_lsc.sh run them)
add_executable(lean_proto_scenarios sim_scenarios_main.cpp)
target_link_libraries(lean_proto_scenarios PRIVATE lean_proto)
set_target_properties(lean_proto_scenarios PROPERTIES
    BUILD_RPATH "${LORAMESHER_LEAN_PREFIX}/lib/lean")
add_executable(lean_proto_lsp sim_lsp_main.cpp)
target_link_libraries(lean_proto_lsp PRIVATE lean_proto)
set_target_properties(lean_proto_lsp PROPERTIES
    BUILD_RPATH "${LORAMESHER_LEAN_PREFIX}/lib/lean")
add_executable(lean_proto_lsc sim_lsc_main.cpp)
target_link_libraries(lean_proto_lsc PRIVATE lean_proto)
set_target_properties(lean_proto_lsc PROPERTIES
    BUILD_RPATH "${LORAMESHER_LEAN_PREFIX}/lib/lean")
