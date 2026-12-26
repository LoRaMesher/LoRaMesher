/**
 * @file lora_airtime_test.cpp
 * @brief Tests for the Semtech time-on-air reference helper.
 *
 * These lock in the LDRO-correct airtime values that the TDMA slot sizing
 * depends on. The values mirror the SX127x/SX126x datasheet formula and are
 * independent of any radio driver, so they catch a driver that reports a
 * Low Data Rate Optimization state inconsistent with the configured
 * spreading factor and bandwidth.
 */

#include <gtest/gtest.h>

#include "utils/lora_airtime.hpp"

#ifdef ARDUINO

TEST(LoRaAirtimeTest, SkipOnArduino) {
    GTEST_SKIP();
}

#else

namespace loramesher {
namespace airtime {
namespace {

// SX1278 / SX1276 defaults used throughout: CR 4/7, 8-symbol preamble,
// CRC on, explicit header.
constexpr uint8_t kCodingRateDenom = 7;
constexpr uint16_t kPreamble = 8;
constexpr bool kCrc = true;
constexpr bool kExplicitHeader = true;

uint32_t Toa(uint8_t sf, float bw_khz, uint16_t bytes, bool ldro) {
    return CalculateTimeOnAirMs(sf, bw_khz, kCodingRateDenom, bytes, kPreamble,
                                kCrc, kExplicitHeader, ldro);
}

// ---------------------------------------------------------------------------
// LDRO auto decision: matches the SF/BW table observed on hardware.
// ---------------------------------------------------------------------------

TEST(LoRaAirtimeTest, LdroEnabledOnlyWhenSymbolTimeAtLeast16ms) {
    // Symbol time >= 16 ms -> LDRO on.
    EXPECT_TRUE(ShouldEnableLdro(12, 125.0f));  // 32.768 ms
    EXPECT_TRUE(ShouldEnableLdro(12, 250.0f));  // 16.384 ms
    EXPECT_TRUE(ShouldEnableLdro(11, 125.0f));  // 16.384 ms

    // Symbol time < 16 ms -> LDRO off.
    EXPECT_FALSE(ShouldEnableLdro(12, 500.0f));  // 8.192 ms
    EXPECT_FALSE(ShouldEnableLdro(11, 250.0f));  // 8.192 ms
    EXPECT_FALSE(ShouldEnableLdro(10, 125.0f));  // 8.192 ms
    EXPECT_FALSE(ShouldEnableLdro(9, 125.0f));   // 4.096 ms
    EXPECT_FALSE(ShouldEnableLdro(7, 125.0f));   // 1.024 ms
}

// ---------------------------------------------------------------------------
// Known-good airtime values at SF12/BW125 (LDRO on).
// ---------------------------------------------------------------------------

TEST(LoRaAirtimeTest, KnownValuesSf12Bw125WithLdro) {
    EXPECT_NEAR(Toa(12, 125.0f, 24, /*ldro=*/true), 1810u, 3u);
    EXPECT_NEAR(Toa(12, 125.0f, 48, /*ldro=*/true), 2957u, 3u);
}

// ---------------------------------------------------------------------------
// The bug signature: a stale (off) LDRO underestimates airtime by a whole
// code block at sizes that straddle a symbol-block boundary, but not at
// every size. Slot sizing built on the underestimate desynchronizes nodes.
// ---------------------------------------------------------------------------

TEST(LoRaAirtimeTest, StaleLdroUnderestimatesAirtimeAtSf12Bw125) {
    // 24 bytes: one 7-symbol block (~229 ms) shorter with LDRO off.
    uint32_t with_ldro_24 = Toa(12, 125.0f, 24, true);
    uint32_t without_ldro_24 = Toa(12, 125.0f, 24, false);
    EXPECT_GT(with_ldro_24, without_ldro_24);
    EXPECT_NEAR(with_ldro_24 - without_ldro_24, 229u, 5u);

    // 48 bytes: two blocks (~458 ms) shorter.
    uint32_t with_ldro_48 = Toa(12, 125.0f, 48, true);
    uint32_t without_ldro_48 = Toa(12, 125.0f, 48, false);
    EXPECT_GT(with_ldro_48, without_ldro_48);
    EXPECT_NEAR(with_ldro_48 - without_ldro_48, 458u, 5u);
}

TEST(LoRaAirtimeTest, LdroDoesNotChangeAirtimeAtBoundaryInsensitiveSize) {
    // 20 bytes lands in the same symbol block either way, so the stale LDRO
    // state happens to be harmless here.
    EXPECT_EQ(Toa(12, 125.0f, 20, true), Toa(12, 125.0f, 20, false));
}

// ---------------------------------------------------------------------------
// Model the begin() ordering bug directly: a driver that computes LDRO from
// the default spreading factor (9) during setBandwidth() and never refreshes
// it for the configured SF. The error appears only where the correct LDRO
// decision differs from that default-SF baseline.
// ---------------------------------------------------------------------------

TEST(LoRaAirtimeTest, StaleDefaultSfLdroOnlyMisestimatesAtSf11AndSf12Bw125) {
    constexpr float kBw = 125.0f;
    // LDRO state a buggy driver retains: computed from the default SF (9).
    const bool stale_ldro = ShouldEnableLdro(9, kBw);
    ASSERT_FALSE(stale_ldro);

    for (uint8_t sf = 7; sf <= 12; ++sf) {
        const bool correct_ldro = ShouldEnableLdro(sf, kBw);
        uint32_t correct = Toa(sf, kBw, 48, correct_ldro);
        uint32_t buggy = Toa(sf, kBw, 48, stale_ldro);
        if (sf >= 11) {
            EXPECT_GT(correct, buggy) << "SF" << static_cast<int>(sf);
        } else {
            EXPECT_EQ(correct, buggy) << "SF" << static_cast<int>(sf);
        }
    }
}

// ---------------------------------------------------------------------------
// Air time table of PROTOCOL_SPEC.md section 9.3: BW 125 kHz, CR 4/5,
// 8-symbol preamble, CRC on, explicit header, LDRO by the automatic rule.
// ---------------------------------------------------------------------------

TEST(LoRaAirtimeTest, ProtocolSpecAirTimeTable) {
    struct Row {
        uint16_t bytes;
        uint32_t ms[6];  // SF7..SF12
    };

    static constexpr Row kTable[] = {
        {21, {57, 103, 185, 371, 741, 1483}},
        {50, {98, 175, 329, 616, 1315, 2302}},
        {100, {174, 308, 554, 1026, 2216, 3940}},
        {200, {318, 564, 1005, 1845, 4018, 7217}},
        {255, {400, 707, 1250, 2296, 5001, 9019}},
    };
    constexpr float kBw = 125.0f;
    constexpr uint8_t kCr = 5;

    for (const Row& row : kTable) {
        for (uint8_t sf = 7; sf <= 12; ++sf) {
            EXPECT_EQ(CalculateTimeOnAirMs(sf, kBw, kCr, row.bytes, kPreamble,
                                           kCrc, kExplicitHeader,
                                           ShouldEnableLdro(sf, kBw)),
                      row.ms[sf - 7])
                << row.bytes << " bytes at SF" << static_cast<int>(sf);
        }
    }
}

/**
 * @brief The latency taken off a receive tick grows with the symbol time
 * and never passes what a board shows. The published report latency of the
 * SX127x at 125 kHz is the reference for the part of the demodulator, and
 * 17 ms was measured for a whole frame at SF10 on SX1276 boards. Lean: not
 * modelled.
 */
TEST(LoRaAirtimeTest, FrameLatencyIsALowerBoundForEveryModulation) {
    // Microseconds from the last symbol to the receive interrupt, SF7..SF12
    static constexpr uint32_t kPublishedUs[] = {0,    1648,  3265,
                                                7049, 13641, 31189};
    for (uint8_t sf = 7; sf <= 12; ++sf) {
        const uint32_t bound_us = DemodulatorReportLatencyUs(sf, 125.0f);
        const uint32_t published_us = kPublishedUs[sf - 7];
        // At most 0.1 ms above (SF7, where the reference is 0) and 3.4 ms
        // below
        EXPECT_LE(bound_us, published_us + 100u) << static_cast<int>(sf);
        EXPECT_GE(bound_us + 3400u, published_us) << static_cast<int>(sf);
        // The same symbol time gives the same latency at another bandwidth
        EXPECT_EQ(DemodulatorReportLatencyUs(sf, 250.0f),
                  sf > 7 ? DemodulatorReportLatencyUs(sf - 1, 125.0f)
                         : DemodulatorReportLatencyUs(6, 125.0f));
    }
    EXPECT_EQ(DemodulatorReportLatencyUs(10, 0.0f), 0u);

    // The whole frame: the value for the measured modulation, below the
    // 17 ms it showed by less than half the 25 ms a join allows
    EXPECT_EQ(FrameLatencyMs(10, 125.0f), 11u);
    EXPECT_EQ(FrameLatencyMs(7, 125.0f), 5u);
    EXPECT_EQ(FrameLatencyMs(12, 125.0f), 32u);
}

/**
 * @brief Settings out of range give no airtime. A radio configuration stores
 * its values as given, so a spreading factor of 200 or a bandwidth of 0 can
 * reach these functions before the configuration is validated.
 */
TEST(LoRaAirtimeTest, SettingsOutOfRangeGiveZero) {
    for (const uint8_t sf : {uint8_t{0}, uint8_t{4}, uint8_t{13}, uint8_t{32},
                             uint8_t{200}, uint8_t{255}}) {
        EXPECT_FALSE(ShouldEnableLdro(sf, 125.0f)) << int(sf);
        EXPECT_EQ(CalculateTimeOnAirMs(sf, 125.0f, 5, 50, 8, true, true, false),
                  0u)
            << int(sf);
        EXPECT_EQ(CalculateTimeOnAirUs(sf, 125.0f, 5, 50, 8, true, true, false),
                  0u)
            << int(sf);
    }
    EXPECT_EQ(CalculateTimeOnAirMs(7, 0.0f, 5, 50, 8, true, true, false), 0u);
    EXPECT_GT(CalculateTimeOnAirMs(5, 125.0f, 5, 50, 8, true, true, false), 0u);
    EXPECT_GT(CalculateTimeOnAirMs(12, 125.0f, 5, 50, 8, true, true, false),
              0u);
}

}  // namespace
}  // namespace airtime
}  // namespace loramesher

#endif  // ARDUINO
