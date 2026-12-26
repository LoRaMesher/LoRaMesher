/**
 * @file listen_plan_test.cpp
 * @brief Listen windows of a slot as a function of the radio settings, the
 *        guard time and the age of the schedule
 */

#include <gtest/gtest.h>

#include <cstdint>

#include "protocols/lora_mesh/services/listen_window.hpp"

namespace loramesher {
namespace test {

using protocols::lora_mesh::kClockDriftPpm;
using protocols::lora_mesh::kListenQueryMarginMs;
using protocols::lora_mesh::kSubslotStartJitterMs;
using protocols::lora_mesh::kTxStartLatencyBudgetMs;
using protocols::lora_mesh::ListenDetectTimeMs;
using protocols::lora_mesh::ListenDriftAllowanceMs;
using protocols::lora_mesh::ListenLatestStartMs;
using protocols::lora_mesh::ListenPlan;

namespace {
constexpr uint32_t kGuardMs = 50;
constexpr float kBandwidthKhz = 125.0F;
constexpr uint16_t kPreamble = 8;
}  // namespace

TEST(ListenPlanTest, DetectTimeIsThePreambleAndFiveSymbols) {
    // Symbol time: 1.024 ms at SF7, 8.192 ms at SF10, 32.768 ms at SF12
    EXPECT_EQ(ListenDetectTimeMs(7, kBandwidthKhz, kPreamble), 14u);
    EXPECT_EQ(ListenDetectTimeMs(10, kBandwidthKhz, kPreamble), 107u);
    EXPECT_EQ(ListenDetectTimeMs(12, kBandwidthKhz, kPreamble), 426u);
    // A longer preamble takes longer to pass
    EXPECT_EQ(ListenDetectTimeMs(10, kBandwidthKhz, 16), 173u);
    // Twice the bandwidth, half the time
    EXPECT_EQ(ListenDetectTimeMs(10, 250.0F, kPreamble), 54u);
    EXPECT_EQ(ListenDetectTimeMs(10, 0.0F, kPreamble), 0u);
}

TEST(ListenPlanTest, GuardedWindowPerSpreadingFactor) {
    struct Case {
        uint8_t sf;
        uint32_t slot_ms;
        uint32_t close_ms;
    };

    // Slot durations of a 51 byte packet with a 50 ms guard
    const Case cases[] = {{7, 250, 169}, {10, 900, 262}, {12, 3300, 581}};
    for (const auto& c : cases) {
        const ListenPlan plan = ListenPlan::Guarded(
            c.slot_ms, kGuardMs, 0,
            ListenDetectTimeMs(c.sf, kBandwidthKhz, kPreamble));
        ASSERT_EQ(plan.Count(), 1u) << "SF" << int(c.sf);
        EXPECT_EQ(plan.At(0).open_ms, 0u);
        EXPECT_EQ(plan.At(0).close_ms, c.close_ms) << "SF" << int(c.sf);
        EXPECT_EQ(plan.ListenTimeMs(), c.close_ms);
    }
}

TEST(ListenPlanTest, WindowCoversTheLatestStartAndItsDetection) {
    const uint32_t detect = ListenDetectTimeMs(10, kBandwidthKhz, kPreamble);
    const ListenPlan plan = ListenPlan::Guarded(900, kGuardMs, 0, detect);
    // A sender is served at most kTxStartLatencyBudgetMs into its slot and
    // then waits one guard time
    EXPECT_EQ(ListenLatestStartMs(kGuardMs, false),
              kGuardMs + kTxStartLatencyBudgetMs);
    EXPECT_GE(plan.At(0).close_ms,
              ListenLatestStartMs(kGuardMs, false) + detect);
    // A sender that slept until its subslot is late by less
    EXPECT_EQ(ListenLatestStartMs(480, true), 480 + kSubslotStartJitterMs);
}

TEST(ListenPlanTest, DriftSinceTheLastBeaconWidensTheWindow) {
    EXPECT_EQ(ListenDriftAllowanceMs(0), 0u);
    EXPECT_EQ(ListenDriftAllowanceMs(1), 1u);  // rounded up
    // One superframe of the testbed (46 slots of 900 ms)
    EXPECT_EQ(ListenDriftAllowanceMs(41400), 5u);
    // Two superframes of 205 s: the largest age a member has before a
    // missed beacon is counted
    const uint32_t largest_age_ms = 2 * 205000;
    const uint32_t drift = ListenDriftAllowanceMs(largest_age_ms);
    EXPECT_EQ(drift, 41u);
    EXPECT_EQ(drift, (largest_age_ms / 1000) * kClockDriftPpm / 1000);

    const uint32_t detect = ListenDetectTimeMs(10, kBandwidthKhz, kPreamble);
    const ListenPlan fresh = ListenPlan::Guarded(900, kGuardMs, 0, detect);
    const ListenPlan aged = ListenPlan::Guarded(900, kGuardMs, drift, detect);
    ASSERT_EQ(aged.Count(), 1u);
    EXPECT_EQ(aged.At(0).close_ms, fresh.At(0).close_ms + drift);
    // A sender that is late by its latency budget and by the whole drift
    // is still detected inside the window
    EXPECT_GE(aged.At(0).close_ms,
              ListenLatestStartMs(kGuardMs, false) + drift + detect);
}

TEST(ListenPlanTest, DriftAboveTheGuardTimeListensToTheWholeSlot) {
    const uint32_t detect = ListenDetectTimeMs(12, kBandwidthKhz, kPreamble);
    // 500 s since a beacon is 50 ms of drift: still covered by the guard
    EXPECT_FALSE(ListenPlan::Guarded(3300, kGuardMs,
                                     ListenDriftAllowanceMs(500000), detect)
                     .IsWholeSlot());
    // Two superframes of 411 s: an early sender would start before the
    // slot, so no window is used
    const uint32_t drift = ListenDriftAllowanceMs(2u * 411000u);
    EXPECT_GT(drift, kGuardMs);
    EXPECT_TRUE(
        ListenPlan::Guarded(3300, kGuardMs, drift, detect).IsWholeSlot());
    const uint32_t starts[] = {50, 1680};
    EXPECT_TRUE(
        ListenPlan::Subslots(3300, starts, 2, kGuardMs, drift, 0, detect)
            .IsWholeSlot());
}

TEST(ListenPlanTest, WindowThatLeavesNoTimeToSleepIsTheWholeSlot) {
    // SF12 detection in a 600 ms slot: the window would end at the slot end
    EXPECT_TRUE(
        ListenPlan::Guarded(600, kGuardMs, 0,
                            ListenDetectTimeMs(12, kBandwidthKhz, kPreamble))
            .IsWholeSlot());
    // A radio setting without a detection time
    EXPECT_TRUE(ListenPlan::Guarded(900, kGuardMs, 0, 0).IsWholeSlot());
}

TEST(ListenPlanTest, OneWindowPerSubslotStart) {
    // SF10 discovery slot: two subslots, the second starts at 480 ms
    const uint32_t detect = ListenDetectTimeMs(10, kBandwidthKhz, kPreamble);
    const uint32_t starts[] = {50, 480};
    const ListenPlan plan =
        ListenPlan::Subslots(900, starts, 2, kGuardMs, 0, kGuardMs, detect);
    ASSERT_EQ(plan.Count(), 2u);
    // First start: from the slot start, late by the latency budget
    EXPECT_EQ(plan.At(0).open_ms, 0u);
    EXPECT_EQ(plan.At(0).close_ms, 50 + kTxStartLatencyBudgetMs + kGuardMs +
                                       detect + kListenQueryMarginMs);
    // Second start: one guard early, late by the subslot jitter
    EXPECT_EQ(plan.At(1).open_ms, 480 - kGuardMs - kListenQueryMarginMs);
    EXPECT_EQ(plan.At(1).close_ms, 480 + kSubslotStartJitterMs + kGuardMs +
                                       detect + kListenQueryMarginMs);
    EXPECT_LT(plan.ListenTimeMs(), 900u * 2 / 3);
}

TEST(ListenPlanTest, WindowsThatTouchAreJoined) {
    // SF7: five subslots of 44 ms in a 250 ms slot leave no gap
    const uint32_t detect = ListenDetectTimeMs(7, kBandwidthKhz, kPreamble);
    const uint32_t starts[] = {50, 94, 138, 182, 226};
    EXPECT_TRUE(
        ListenPlan::Subslots(250, starts, 5, kGuardMs, 0, kGuardMs, detect)
            .IsWholeSlot());
    // Two starts 100 ms apart in a long slot become one window
    const uint32_t near[] = {50, 150};
    const ListenPlan plan =
        ListenPlan::Subslots(2000, near, 2, kGuardMs, 0, 0, detect);
    ASSERT_EQ(plan.Count(), 1u);
    EXPECT_EQ(plan.At(0).open_ms, 0u);
    EXPECT_EQ(plan.At(0).close_ms,
              150 + kSubslotStartJitterMs + detect + kListenQueryMarginMs);
}

TEST(ListenPlanTest, MoreStartsThanAPlanHoldsIsTheWholeSlot) {
    const uint32_t starts[] = {50, 250, 450, 650, 850, 1050, 1250, 1450, 1650};
    EXPECT_TRUE(ListenPlan::Subslots(3300, starts, 9, kGuardMs, 0, 0, 14)
                    .IsWholeSlot());
    EXPECT_TRUE(ListenPlan::Subslots(3300, starts, 0, kGuardMs, 0, 0, 14)
                    .IsWholeSlot());
}

TEST(ListenPlanTest, StepFollowsTheWindows) {
    const uint32_t detect = ListenDetectTimeMs(10, kBandwidthKhz, kPreamble);
    const uint32_t starts[] = {50, 480};
    const ListenPlan plan =
        ListenPlan::Subslots(900, starts, 2, kGuardMs, 0, kGuardMs, detect);
    const uint32_t close0 = plan.At(0).close_ms;
    const uint32_t open1 = plan.At(1).open_ms;
    const uint32_t close1 = plan.At(1).close_ms;

    auto step = plan.StepAt(0);
    EXPECT_TRUE(step.listen);
    EXPECT_TRUE(step.has_next);
    EXPECT_EQ(step.next_ms, close0);

    step = plan.StepAt(close0);  // the close itself is outside the window
    EXPECT_FALSE(step.listen);
    EXPECT_TRUE(step.has_next);
    EXPECT_EQ(step.next_ms, open1);

    step = plan.StepAt(open1);
    EXPECT_TRUE(step.listen);
    EXPECT_EQ(step.next_ms, close1);

    step = plan.StepAt(close1 + 1);
    EXPECT_FALSE(step.listen);
    EXPECT_FALSE(step.has_next);

    // A whole-slot plan has no steps
    const ListenPlan whole;
    EXPECT_TRUE(whole.IsWholeSlot());
    EXPECT_FALSE(whole.StepAt(10).listen);
    EXPECT_FALSE(whole.StepAt(10).has_next);
}

}  // namespace test
}  // namespace loramesher
