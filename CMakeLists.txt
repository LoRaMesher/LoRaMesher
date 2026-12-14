cmake_minimum_required(VERSION 3.14)
project(LoRaMesher VERSION 2.0.0 LANGUAGES CXX)

# Include ESP-IDF project.cmake only when not building for desktop
if(NOT DEFINED BUILD_DESKTOP OR NOT BUILD_DESKTOP)
    if(DEFINED ENV{PLATFORMIO})
        include($ENV{PLATFORMIO_CMAKE_TOOLCHAIN_DIR}/project.cmake)
    elseif(DEFINED ENV{IDF_PATH})
        include($ENV{IDF_PATH}/tools/cmake/project.cmake)
    else()
        message(STATUS "ESP-IDF path not found. Building without ESP-IDF support.")
        # Continue without ESP-IDF for desktop builds
    endif()
endif()

# Set C++ standard
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(LORAMESHER_SIM
    "Desktop simulation profile: deterministic fiber RTOS, optimised, all log calls compiled in"
    OFF)

option(LORAMESHER_LEAN_PROTOCOLS
    "Simulation tests of protocol step functions compiled from Lean (tools/lean_proto)"
    OFF)

# Build type
if(NOT CMAKE_BUILD_TYPE)
    if(LORAMESHER_SIM)
        set(CMAKE_BUILD_TYPE Release)
    else()
        set(CMAKE_BUILD_TYPE Debug)
    endif()
endif()

if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    message(WARNING "Clang compiler required! Current: ${CMAKE_CXX_COMPILER_ID}")
endif()

# Compiler warnings
option(LORAMESHER_WERROR "Treat compiler warnings as errors" ON)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    add_compile_options(-Wall -Wextra -Wpedantic
        # ##__VA_ARGS__ is a GNU extension used for cppcheck < 2.14 compatibility
        # (cppcheck's simplecpp parser does not support C++20 __VA_OPT__).
        # See src/utils/logger.hpp and https://github.com/danmar/simplecpp/issues/191
        -Wno-gnu-zero-variadic-macro-arguments
    )
    if(LORAMESHER_WERROR)
        add_compile_options(-Werror)
    endif()
elseif(MSVC)
    add_compile_options(/W4)
    if(LORAMESHER_WERROR)
        add_compile_options(/WX)
    endif()
endif()

# Generate compile_commands.json for tooling
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Options
option(BUILD_TESTING "Build tests" ON)
option(BUILD_DESKTOP "Build for desktop environment instead of embedded" OFF)

# Same settings as the PlatformIO env test_native_sim: -O2 without NDEBUG, the
# fiber RTOS (src/os/rtos_sim.hpp), log level chosen at run time (default: error).
if(LORAMESHER_SIM)
    if(NOT BUILD_DESKTOP)
        message(FATAL_ERROR "LORAMESHER_SIM requires BUILD_DESKTOP=ON")
    endif()
    set(CMAKE_CXX_FLAGS_RELEASE "-O2")
    add_compile_definitions(
        LORAMESHER_RTOS_SIM
        LORAMESHER_LOG_LEVEL=0
        LORAMESHER_RUNTIME_LOG_DEFAULT=3
    )
    # List the tests of each executable when ctest runs, not after every link
    set(CMAKE_GTEST_DISCOVER_TESTS_DISCOVERY_MODE PRE_TEST)
endif()

# Download and configure RadioLib
include(FetchContent)
FetchContent_Declare(
    radiolib
    GIT_REPOSITORY https://github.com/jgromes/RadioLib.git
    GIT_TAG 7.7.1
)
FetchContent_MakeAvailable(radiolib)

# Mark all RadioLib include directories as system includes
get_target_property(RADIOLIB_INCLUDES RadioLib INTERFACE_INCLUDE_DIRECTORIES)

if(RADIOLIB_INCLUDES)
    target_include_directories(RadioLib SYSTEM INTERFACE ${RADIOLIB_INCLUDES})
endif()


# Include directories
include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

# Platform-specific configurations
if(BUILD_DESKTOP)
    message(STATUS "Configuring for desktop build")
    # For desktop builds, ARDUINO is not defined, so system_config.hpp 
    # will automatically use LORAMESHER_BUILD_NATIVE
elseif(ESP_PLATFORM)
    message(STATUS "Configuring for ESP-IDF build")
    # When building with ESP-IDF, it will use its own component registration
    # Will define ARDUINO=100 in src/CMakeLists.txt
else()
    message(STATUS "Configuring for PlatformIO ESP32 build")
    # Will define ARDUINO=100 in src/CMakeLists.txt
endif()

# Add main library
add_subdirectory(src)

# Add tests if enabled
if(BUILD_TESTING AND (BUILD_DESKTOP OR CMAKE_TESTING_ENABLED))
    enable_testing()
    add_subdirectory(test)
    # Scenario runner of the simulation profile (tools/lmsim/README.md)
    if(LORAMESHER_SIM)
        add_subdirectory(tools/lmsim)
    endif()
    # Protocols compiled from Lean, on the fiber RTOS (tools/lean_proto/README.md)
    if(LORAMESHER_LEAN_PROTOCOLS)
        if(NOT LORAMESHER_SIM)
            message(FATAL_ERROR "LORAMESHER_LEAN_PROTOCOLS requires LORAMESHER_SIM=ON")
        endif()
        add_subdirectory(tools/lean_proto)
    endif()
endif()

# Print configuration
message(STATUS "Configuration:")
message(STATUS "  Build type: ${CMAKE_BUILD_TYPE}")
message(STATUS "  Build testing: ${BUILD_TESTING}")
message(STATUS "  Build for desktop: ${BUILD_DESKTOP}")