/**
 * @file test_build_options.cpp
 * @brief Entry point for the tests of the compile-time options.
 *
 * Run the build without the authenticated mode with:
 *   pio test -e test_native_no_authenticated_mode
 */
#include <gtest/gtest.h>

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
