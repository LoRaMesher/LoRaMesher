/**
 * @file tick_conversion_test.cpp
 * @brief Milliseconds to RTOS ticks, for tick rates other than 1000 Hz
 */

#include <gtest/gtest.h>

#include <cstdint>

#include "os/tick_conversion.hpp"

using loramesher::os::MsToTicksRoundedUp;

TEST(TickConversionTest, OneTickPerMillisecondKeepsTheValue) {
    EXPECT_EQ(MsToTicksRoundedUp(0, 1000), 0u);
    EXPECT_EQ(MsToTicksRoundedUp(1, 1000), 1u);
    EXPECT_EQ(MsToTicksRoundedUp(150, 1000), 150u);
}

TEST(TickConversionTest, ASlowerTickGivesFewerTicks) {
    // 150 ms are 15 ticks of 10 ms, not 150 ticks (1.5 s)
    EXPECT_EQ(MsToTicksRoundedUp(150, 100), 15u);
    EXPECT_EQ(MsToTicksRoundedUp(1000, 100), 100u);
    EXPECT_EQ(MsToTicksRoundedUp(3000, 250), 750u);
}

TEST(TickConversionTest, TheWaitIsNeverShorterThanAsked) {
    EXPECT_EQ(MsToTicksRoundedUp(1, 100), 1u);
    EXPECT_EQ(MsToTicksRoundedUp(9, 100), 1u);
    EXPECT_EQ(MsToTicksRoundedUp(11, 100), 2u);
    EXPECT_EQ(MsToTicksRoundedUp(105, 100), 11u);
    EXPECT_EQ(MsToTicksRoundedUp(0, 100), 0u);
}

TEST(TickConversionTest, ALargeTimeDoesNotBecomeWaitForEver) {
    EXPECT_EQ(MsToTicksRoundedUp(UINT32_MAX, 1000), UINT32_MAX - 1u);
    EXPECT_EQ(MsToTicksRoundedUp(UINT32_MAX - 1u, 2000), UINT32_MAX - 1u);
    EXPECT_EQ(MsToTicksRoundedUp(4000000000u, 100), 400000000u);
}
