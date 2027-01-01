/**
 * @file test_task_watchdog.cpp
 * @brief Entry point for the task watchdog integration tests.
 *
 * Run with:
 *   pio test -e test_native --filter "protocols/lora_mesh/services/test_task_watchdog"
 */
#include <gtest/gtest.h>

#include "os/rtos.hpp"

#if defined(ARDUINO)
#include <Arduino.h>

void setup() {
    Serial.begin(115200);
    ::testing::InitGoogleTest();
    if (RUN_ALL_TESTS()) {}
}

void loop() {}

#else
int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    // The exit code is non-zero when a test case fails.
    return RUN_ALL_TESTS();
}
#endif
