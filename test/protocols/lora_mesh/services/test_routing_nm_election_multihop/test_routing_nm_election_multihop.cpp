/**
 * @file test_routing_nm_election_multihop.cpp
 * @brief Entry point for multi-hop network manager election tests.
 *
 * Run with:
 *   pio test -e test_native --filter "protocols/lora_mesh/services/test_routing_nm_election_multihop"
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
