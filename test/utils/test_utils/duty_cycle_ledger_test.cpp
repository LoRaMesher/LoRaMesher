/**
 * @file duty_cycle_ledger_test.cpp
 * @brief Duty cycle ledger: accounting, window roll-over and tick wrap
 *
 * Airtimes are computed by hand from the Semtech equation. With SF7 at
 * 125 kHz one symbol lasts 1024 us; with SF12 at 125 kHz it lasts 32768 us.
 */

#include <gtest/gtest.h>

#include <cstdint>

#include "types/configurations/duty_cycle_config.hpp"
#include "utils/duty_cycle_ledger.hpp"
#include "utils/lora_airtime.hpp"

#ifdef ARDUINO

TEST(DutyCycleLedgerTest, SkipOnArduino) {
    GTEST_SKIP();
}

#else

namespace loramesher {
namespace utils {
namespace {

/// Time on air with CR 4/5, 8-symbol preamble, CRC on and explicit header
uint32_t ToaUs(uint8_t sf, float bw_khz, uint16_t bytes) {
    return airtime::CalculateTimeOnAirUs(sf, bw_khz, 5, bytes, 8, true, true,
                                         airtime::ShouldEnableLdro(sf, bw_khz));
}

/// One-minute window at 1 %: buckets of one second, a budget of 600 ms
DutyCycleConfig MinuteWindow() {
    DutyCycleConfig config;
    config.window_ms = 60000;
    config.limit = 0.01f;
    return config;
}

// ---------------------------------------------------------------------------
// Time on air in microseconds
// ---------------------------------------------------------------------------

TEST(AirtimeMicrosecondsTest, MatchesHandComputedFrames) {
    // 16 bytes at SF7: ceil(144 / 28) = 6 blocks, 8 + 6 * 5 = 38 payload
    // symbols, 12.25 preamble symbols: 50.25 * 1024 us
    EXPECT_EQ(ToaUs(7, 125.0f, 16), 51456u);
    // 242 bytes at SF7: ceil(1952 / 28) = 70 blocks, 358 payload symbols:
    // 370.25 * 1024 us
    EXPECT_EQ(ToaUs(7, 125.0f, 242), 379136u);
    // 51 bytes at SF12 with low data rate optimisation: ceil(404 / 40) = 11
    // blocks, 63 payload symbols: 75.25 * 32768 us
    EXPECT_EQ(ToaUs(12, 125.0f, 51), 2465792u);
    // No payload at SF7: ceil(16 / 28) = 1 block, 13 payload symbols:
    // 25.25 * 1024 us
    EXPECT_EQ(ToaUs(7, 125.0f, 0), 25856u);
}

TEST(AirtimeMicrosecondsTest, RoundsUpWhenTheSymbolIsNotWholeMicroseconds) {
    // 201 quarter symbols of 128 chips at 41.7 kHz: 154244.6 us
    EXPECT_EQ(ToaUs(7, 41.7f, 16), 154245u);
}

TEST(AirtimeMicrosecondsTest, AgreesWithTheMillisecondFunction) {
    for (uint8_t sf = 7; sf <= 12; ++sf) {
        for (uint16_t bytes = 0; bytes <= 255; ++bytes) {
            const bool ldro = airtime::ShouldEnableLdro(sf, 125.0f);
            const uint32_t ms = airtime::CalculateTimeOnAirMs(
                sf, 125.0f, 5, bytes, 8, true, true, ldro);
            const uint32_t us = ToaUs(sf, 125.0f, bytes);
            EXPECT_NEAR(static_cast<double>(us) / 1000.0,
                        static_cast<double>(ms), 0.51)
                << "SF" << static_cast<int>(sf) << " " << bytes << " bytes";
        }
    }
}

TEST(AirtimeMicrosecondsTest, ZeroBandwidthGivesZero) {
    EXPECT_EQ(
        airtime::CalculateTimeOnAirUs(7, 0.0f, 5, 16, 8, true, true, false),
        0u);
}

// ---------------------------------------------------------------------------
// Accounting
// ---------------------------------------------------------------------------

TEST(DutyCycleLedgerTest, DefaultsAreOneHourAtOnePercent) {
    DutyCycleLedger ledger;
    EXPECT_EQ(ledger.GetWindowMs(), 3600000u);
    EXPECT_EQ(ledger.GetLimitPpm(), 10000u);
    EXPECT_EQ(ledger.GetBudgetUs(), 36000000u);
    EXPECT_EQ(ledger.GetBucketMs(), 60000u);
    EXPECT_EQ(ledger.GetAirtimeUs(0), 0u);
    EXPECT_EQ(ledger.GetRecordedFrames(), 0u);
}

TEST(DutyCycleLedgerTest, AddsTheAirtimeOfEveryFrameExactly) {
    DutyCycleLedger ledger;
    ledger.Record(1000, ToaUs(7, 125.0f, 16));
    ledger.Record(1500, ToaUs(7, 125.0f, 242));
    ledger.Record(700000, ToaUs(12, 125.0f, 51));

    EXPECT_EQ(ledger.GetAirtimeUs(700000), 51456u + 379136u + 2465792u);
    EXPECT_EQ(ledger.GetRecordedFrames(), 3u);
}

TEST(DutyCycleLedgerTest, AirtimeLeavesTheAccountAfterALongSilence) {
    // Nothing reads or writes the ledger for more than 2^31 ms (24.86 days)
    constexpr uint32_t kLongSilenceMs = 0x80000000u + 5000u;
    for (uint32_t start : {1000u, 0xFFFF0000u}) {
        DutyCycleLedger ledger;
        ledger.Record(start, ToaUs(12, 125.0f, 51));
        ASSERT_GT(ledger.GetAirtimeUs(start), 0u);

        EXPECT_EQ(ledger.GetAirtimeUs(start + kLongSilenceMs), 0u)
            << "airtime of 24.86 days ago still counts, start " << start;
    }
}

TEST(DutyCycleLedgerTest, OlderReadingLeavesTheAccountAlone) {
    DutyCycleLedger ledger;
    ledger.Record(700000, ToaUs(12, 125.0f, 51));
    // A reading taken before the last one, as another task can deliver it
    EXPECT_EQ(ledger.GetAirtimeUs(699000), 2465792u);
    EXPECT_EQ(ledger.GetAirtimeUs(700000), 2465792u);
}

TEST(DutyCycleLedgerTest, BudgetFollowsWindowAndLimit) {
    DutyCycleConfig config;
    config.window_ms = 3600000;
    config.limit = 0.1f;
    DutyCycleLedger ten_percent(config);
    EXPECT_EQ(ten_percent.GetBudgetUs(), 360000000u);

    config.limit = 0.001f;
    DutyCycleLedger tenth_of_percent(config);
    EXPECT_EQ(tenth_of_percent.GetBudgetUs(), 3600000u);

    DutyCycleLedger minute(MinuteWindow());
    EXPECT_EQ(minute.GetBudgetUs(), 600000u);
    EXPECT_EQ(minute.GetBucketMs(), 1000u);
}

TEST(DutyCycleLedgerTest, InvalidSettingsAreRefused) {
    DutyCycleConfig config;
    config.limit = 0.0f;
    EXPECT_FALSE(config.IsValid());
    config.limit = 1.5f;
    EXPECT_FALSE(config.IsValid());
    config.limit = 0.01f;
    config.window_ms = 999;
    EXPECT_FALSE(config.IsValid());
    config.window_ms = 86400001;
    EXPECT_FALSE(config.IsValid());

    DutyCycleLedger ledger(MinuteWindow());
    ledger.Record(0, 1000);
    EXPECT_FALSE(ledger.Configure(config));
    EXPECT_EQ(ledger.GetWindowMs(), 60000u);
    EXPECT_EQ(ledger.GetAirtimeUs(0), 1000u);

    // A ledger built from invalid settings uses the defaults
    DutyCycleLedger fallback(config);
    EXPECT_EQ(fallback.GetWindowMs(), 3600000u);
    EXPECT_EQ(fallback.GetBudgetUs(), 36000000u);
}

TEST(DutyCycleLedgerTest, ConfigureAndResetClearTheAccount) {
    DutyCycleLedger ledger;
    ledger.Record(10, 5000);
    EXPECT_TRUE(ledger.Configure(MinuteWindow()));
    EXPECT_EQ(ledger.GetAirtimeUs(20), 0u);
    EXPECT_EQ(ledger.GetRecordedFrames(), 0u);

    ledger.Record(30, 7000);
    ledger.Reset();
    EXPECT_EQ(ledger.GetAirtimeUs(40), 0u);
    EXPECT_EQ(ledger.GetWindowMs(), 60000u);
}

// ---------------------------------------------------------------------------
// Window roll-over
// ---------------------------------------------------------------------------

TEST(DutyCycleLedgerTest, AFrameLeavesBetweenOneWindowAndOneBucketLater) {
    DutyCycleLedger ledger(MinuteWindow());
    const uint32_t t0 = 5000;
    ledger.Record(t0, 100000);
    ledger.Record(t0 + 30000, 200000);

    // One whole window after the first frame it still counts
    EXPECT_EQ(ledger.GetAirtimeUs(t0 + 60000), 300000u);
    EXPECT_EQ(ledger.GetAirtimeUs(t0 + 60999), 300000u);
    // One bucket later it is gone
    EXPECT_EQ(ledger.GetAirtimeUs(t0 + 61000), 200000u);
    EXPECT_EQ(ledger.GetAirtimeUs(t0 + 90999), 200000u);
    EXPECT_EQ(ledger.GetAirtimeUs(t0 + 91000), 0u);
}

TEST(DutyCycleLedgerTest, ReportedAirtimeIsNeverBelowTheLastWindow) {
    // One frame of 1 ms every 700 ms for five minutes; at every frame the
    // account must hold at least the frames of the last 60 s and at most the
    // frames of the last 61 s
    DutyCycleLedger ledger(MinuteWindow());
    const uint32_t kPeriodMs = 700;
    const uint32_t kFrameUs = 1000;
    for (uint32_t i = 0; i < 430; ++i) {
        const uint32_t now = 123 + i * kPeriodMs;
        ledger.Record(now, kFrameUs);
        const uint32_t elapsed = i * kPeriodMs;
        // Frames with a start in (now - span, now]
        auto frames_within = [&](uint32_t span_ms) -> uint64_t {
            const uint32_t reach = (elapsed < span_ms) ? elapsed : span_ms - 1;
            return reach / kPeriodMs + 1;
        };
        const uint64_t used = ledger.GetAirtimeUs(now);
        EXPECT_GE(used, frames_within(60000) * kFrameUs) << "frame " << i;
        EXPECT_LE(used, frames_within(61000) * kFrameUs) << "frame " << i;
    }
}

TEST(DutyCycleLedgerTest, ASilenceLongerThanTheWindowEmptiesTheAccount) {
    DutyCycleLedger ledger(MinuteWindow());
    ledger.Record(0, 400000);
    ledger.Record(59000, 100000);
    EXPECT_EQ(ledger.GetAirtimeUs(59000 + 10 * 60000), 0u);

    ledger.Record(59000 + 10 * 60000, 2000);
    EXPECT_EQ(ledger.GetAirtimeUs(59000 + 10 * 60000 + 500), 2000u);
}

TEST(DutyCycleLedgerTest, AnOlderReadingCountsAsTheSameInstant) {
    DutyCycleLedger ledger(MinuteWindow());
    ledger.Record(10000, 1000);
    ledger.Record(9990, 2000);
    EXPECT_EQ(ledger.GetAirtimeUs(9000), 3000u);
    EXPECT_EQ(ledger.GetAirtimeUs(10000 + 60999), 3000u);
    EXPECT_EQ(ledger.GetAirtimeUs(10000 + 61000), 0u);
}

// ---------------------------------------------------------------------------
// Tick counter wrap
// ---------------------------------------------------------------------------

TEST(DutyCycleLedgerTest, AccountSurvivesTheTickCounterWrap) {
    DutyCycleLedger ledger(MinuteWindow());
    const uint32_t before_wrap = 0xFFFFFFFFu - 20000u;  // 20 s before 2^32
    ledger.Record(before_wrap, 100000);
    ledger.Record(before_wrap + 10000, 50000);
    // 30 s later the counter has wrapped
    const uint32_t after_wrap = before_wrap + 30000;
    ASSERT_LT(after_wrap, before_wrap);
    ledger.Record(after_wrap, 25000);

    EXPECT_EQ(ledger.GetAirtimeUs(after_wrap), 175000u);
    EXPECT_EQ(ledger.GetAirtimeUs(before_wrap + 60999), 175000u);
    EXPECT_EQ(ledger.GetAirtimeUs(before_wrap + 61000), 75000u);
    EXPECT_EQ(ledger.GetAirtimeUs(before_wrap + 71000), 25000u);
    EXPECT_EQ(ledger.GetAirtimeUs(before_wrap + 91000), 0u);
}

TEST(DutyCycleLedgerTest, HourWindowRunsAcrossTheTickCounterWrap) {
    // One frame of 51456 us every 10 s for three hours, starting two hours
    // before the wrap: afterwards the account holds one window of frames
    DutyCycleLedger ledger;
    const uint32_t kFrameUs = 51456;
    const uint32_t start = 0u - 7200000u;
    uint32_t now = start;
    for (uint32_t i = 0; i < 1080; ++i) {
        now = start + i * 10000;
        ledger.Record(now, kFrameUs);
    }
    ASSERT_LT(now, start);
    const uint64_t used = ledger.GetAirtimeUs(now);
    // 360 frames start in one hour, 366 in one hour plus one bucket
    EXPECT_GE(used, 360u * static_cast<uint64_t>(kFrameUs));
    EXPECT_LE(used, 366u * static_cast<uint64_t>(kFrameUs));
}

// ---------------------------------------------------------------------------
// Time until a frame fits
// ---------------------------------------------------------------------------

TEST(DutyCycleLedgerTest, AFrameInsideTheBudgetMayGoNow) {
    DutyCycleLedger ledger(MinuteWindow());
    EXPECT_EQ(ledger.GetTimeUntilAvailableMs(0, 600000), 0u);
    ledger.Record(0, 400000);
    EXPECT_EQ(ledger.GetTimeUntilAvailableMs(100, 200000), 0u);
}

TEST(DutyCycleLedgerTest, AFrameAboveTheWholeBudgetNeverFits) {
    DutyCycleLedger ledger(MinuteWindow());
    EXPECT_EQ(ledger.GetTimeUntilAvailableMs(0, 600001),
              DutyCycleLedger::kNever);
}

TEST(DutyCycleLedgerTest, WaitEndsWhenEnoughOldAirtimeLeaves) {
    DutyCycleLedger ledger(MinuteWindow());
    const uint32_t t0 = 1000;
    ledger.Record(t0, 400000);
    ledger.Record(t0 + 10000, 150000);
    ledger.Record(t0 + 20000, 50000);

    // 100 ms more exceed 600 ms by 100 ms: the 400 ms frame must leave,
    // which happens 61 s after its bucket began
    const uint32_t now = t0 + 20500;
    EXPECT_EQ(ledger.GetTimeUntilAvailableMs(now, 100000), 61000u - 20500u);
    // 500 ms more exceed by 500 ms: the 150 ms frame must leave too
    EXPECT_EQ(ledger.GetTimeUntilAvailableMs(now, 500000), 71000u - 20500u);
    // The whole budget needs an empty account
    EXPECT_EQ(ledger.GetTimeUntilAvailableMs(now, 600000), 81000u - 20500u);

    // The answer holds: one millisecond earlier the frame does not fit yet
    EXPECT_GT(ledger.GetTimeUntilAvailableMs(t0 + 60999, 100000), 0u);
    EXPECT_EQ(ledger.GetTimeUntilAvailableMs(t0 + 61000, 100000), 0u);
}

TEST(DutyCycleLedgerTest, WaitIsRightAcrossTheTickCounterWrap) {
    DutyCycleLedger ledger(MinuteWindow());
    const uint32_t t0 = 0xFFFFFFFFu - 5000u;
    ledger.Record(t0, 600000);
    const uint32_t now = t0 + 10000;  // wrapped
    ASSERT_LT(now, t0);
    EXPECT_EQ(ledger.GetTimeUntilAvailableMs(now, 1000), 51000u);
    EXPECT_EQ(ledger.GetTimeUntilAvailableMs(t0 + 61000, 1000), 0u);
}

}  // namespace
}  // namespace utils
}  // namespace loramesher

#endif  // ARDUINO
