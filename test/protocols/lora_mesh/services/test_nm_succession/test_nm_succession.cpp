/**
 * @file test_nm_succession.cpp
 * @brief Entry point for the ranked Network Manager succession tests.
 *
 * Holds the integration tests of the succession and the benchmark that runs
 * the same manager-loss scenarios with the succession off and on. The
 * benchmark prints one "BENCH," line per run and takes several minutes.
 *
 * Run with:
 *   pio test -e test_native --filter "protocols/lora_mesh/services/test_nm_succession"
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
    if (RUN_ALL_TESTS()) {}
    return 0;
}
#endif
