/**
 * @file test_routing_nm_merge.cpp
 * @brief Entry point for the tests of two separate networks in radio range.
 *
 * Separated from test_routing to allow fast routing tests to run
 * independently. Two networks that hear each other stay separate, and the
 * tests check that neither changes the other.
 *
 * Run with:
 *   pio test -e test_native --filter "protocols/lora_mesh/services/test_routing_nm_merge"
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
