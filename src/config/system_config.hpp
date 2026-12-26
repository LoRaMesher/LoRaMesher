// src/config/system_config.hpp
#pragma once

#if defined(ARDUINO) && ARDUINO >= 100
// Arduino implementations
#include <Arduino.h>

#define LORAMESHER_BUILD_ARDUINO
#else
// Native implementation
#include <stdio.h>
#define LORAMESHER_BUILD_NATIVE
#endif

// #define DEBUG  // Uncomment to enable debug functionality

// 1 when the compiler has C++ exceptions enabled, 0 when the build uses
// -fno-exceptions. The library never throws. It only uses this to guard the
// one place that shields itself from a throwing application callback, and the
// host test doubles.
#ifndef LORAMESHER_HAS_EXCEPTIONS
#if defined(__cpp_exceptions) || defined(__EXCEPTIONS)
#define LORAMESHER_HAS_EXCEPTIONS 1
#else
#define LORAMESHER_HAS_EXCEPTIONS 0
#endif
#endif

// Lowest log level compiled into the library:
// 0=DEBUG, 1=INFO, 2=WARNING, 3=ERROR, 4=NO_LOG.
// Set it as a build flag (-DLORAMESHER_LOG_LEVEL=1) so that every source file
// of the library sees the same value.
#define LORAMESHER_DEFAULT_LOG_LEVEL 2
#ifndef LORAMESHER_LOG_LEVEL
#define LORAMESHER_LOG_LEVEL LORAMESHER_DEFAULT_LOG_LEVEL
#endif

// Periodic "STACK[task] total=.. free=.." line with the stack high-water mark
// of each library task: 1 compiles it in at any log level, 0 leaves it out.
// It follows the log level when not set: present at INFO and DEBUG.
#ifndef LORAMESHER_LOG_STACK_MONITOR
#if LORAMESHER_LOG_LEVEL <= 1
#define LORAMESHER_LOG_STACK_MONITOR 1
#else
#define LORAMESHER_LOG_STACK_MONITOR 0
#endif
#endif
// Routing log lines RT_TX, RT_RX, RT_TABLE and NM_COUNTS (INFO): 1 compiles
// them in, 0 leaves them out. They follow the log level when not set: present
// at INFO and DEBUG. A node also has a run-time switch,
// LoRaMeshProtocolConfig::setRoutingLog().
#ifndef LORAMESHER_LOG_ROUTING
#if LORAMESHER_LOG_LEVEL <= 1
#define LORAMESHER_LOG_ROUTING 1
#else
#define LORAMESHER_LOG_ROUTING 0
#endif
#endif
//#define LOGGER_DISABLE_COLORS   // Disable color output
#define LOGGER_BUFFER_SIZE 128  // Adjust buffer size for your needs
