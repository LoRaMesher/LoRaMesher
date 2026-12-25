/**
 * @file test_interrupt_transmit.cpp
 * @brief Entry point of the interrupt-driven transmit suite
 */

#include <gtest/gtest.h>

#ifdef ARDUINO
#include <Arduino.h>

void setup() {
    Serial.begin(115200);
    ::testing::InitGoogleTest();
}

void loop() {
    if (RUN_ALL_TESTS())
        ;
    delay(1000);
}

#else
int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    // The exit code is non-zero when a test case fails.
    return RUN_ALL_TESTS();
}
#endif
