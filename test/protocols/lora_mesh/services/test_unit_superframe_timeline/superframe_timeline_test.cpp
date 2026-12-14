/**
 * @file superframe_timeline_test.cpp
 * @brief Unit tests for SuperframeTimeline, driven by explicit times
 */
#include <gtest/gtest.h>

#include "protocols/lora_mesh/services/superframe_timeline.hpp"

namespace loramesher {
namespace protocols {
namespace lora_mesh {
namespace {

constexpr uint16_t kSlots = 10;
constexpr uint32_t kSlotMs = 1000;
constexpr uint32_t kSuperframeMs = kSlots * kSlotMs;

class SuperframeTimelineTest : public ::testing::Test {
   protected:
    /// The fixture's timeline, started at @p start
    SuperframeTimeline& StartedAt(uint32_t start) {
        EXPECT_TRUE(timeline_.Start(start));
        return timeline_;
    }

    SuperframeTimeline timeline_{kSlots, kSlotMs};
};

TEST_F(SuperframeTimelineTest, StartSetsStartTimeAndClearsLastSlot) {
    SuperframeTimeline timeline(kSlots, kSlotMs);
    timeline.SetLastSlot(3);

    EXPECT_TRUE(timeline.Start(5000));

    EXPECT_EQ(timeline.StartTime(), 5000u);
    EXPECT_EQ(timeline.EndTime(), 5000u + kSuperframeMs);
    EXPECT_EQ(timeline.LastSlot(), SuperframeTimeline::kNoSlot);
    EXPECT_EQ(timeline.SuperframeDurationMs(), kSuperframeMs);
}

TEST_F(SuperframeTimelineTest, StartKeepsSynchronizedStartTime) {
    SuperframeTimeline timeline(kSlots, kSlotMs);
    timeline.SetStartTime(1234);
    timeline.SetLastSlot(4);
    timeline.SetUpdateStartOnNewSuperframe(false);

    EXPECT_FALSE(timeline.Start(9000));

    EXPECT_EQ(timeline.StartTime(), 1234u);
    EXPECT_EQ(timeline.LastSlot(), 4u);
}

TEST_F(SuperframeTimelineTest, SlotBoundaries) {
    SuperframeTimeline& timeline = StartedAt(1000);

    EXPECT_EQ(timeline.CurrentSlot(999), 0u);  // Before the start
    EXPECT_EQ(timeline.CurrentSlot(1000), 0u);
    EXPECT_EQ(timeline.CurrentSlot(1999), 0u);
    EXPECT_EQ(timeline.CurrentSlot(2000), 1u);
    EXPECT_EQ(timeline.CurrentSlot(10999), 9u);

    EXPECT_EQ(timeline.SlotStartTime(3), 4000u);
    EXPECT_EQ(timeline.SlotEndTime(3), 5000u);
    EXPECT_EQ(timeline.TimeInSlot(4250), 250u);
    EXPECT_EQ(timeline.TimeRemainingInSlot(4250), 750u);
    EXPECT_EQ(timeline.TimeInSlot(500), 0u);
    EXPECT_EQ(timeline.TimeSinceStart(500), 0u);
    EXPECT_EQ(timeline.TimeSinceStart(4250), 3250u);
}

TEST_F(SuperframeTimelineTest, SlotWrapsIntoNextSuperframe) {
    SuperframeTimeline& timeline = StartedAt(1000);

    EXPECT_FALSE(timeline.IsSuperframeOver(10999));
    EXPECT_TRUE(timeline.IsSuperframeOver(11000));
    EXPECT_EQ(timeline.CurrentSlot(11000), 0u);
    EXPECT_EQ(timeline.CurrentSlot(13500), 2u);
}

TEST_F(SuperframeTimelineTest, WithoutAutoAdvanceSlotStaysAtLast) {
    SuperframeTimeline& timeline = StartedAt(1000);
    timeline.SetAutoAdvance(false);

    EXPECT_EQ(timeline.CurrentSlot(10500), 9u);
    EXPECT_EQ(timeline.CurrentSlot(11000), 9u);
    EXPECT_EQ(timeline.CurrentSlot(50000), 9u);
}

TEST_F(SuperframeTimelineTest, UnhandledSlotDetection) {
    SuperframeTimeline& timeline = StartedAt(1000);
    bool new_superframe = true;

    // Nothing handled yet
    EXPECT_TRUE(timeline.IsUnhandledSlot(1000, 0, new_superframe));
    EXPECT_FALSE(new_superframe);

    timeline.SetLastSlot(4);
    EXPECT_FALSE(timeline.IsUnhandledSlot(5500, 4, new_superframe));
    EXPECT_TRUE(timeline.IsUnhandledSlot(6500, 5, new_superframe));
    EXPECT_FALSE(new_superframe);

    // A lower slot before the superframe ended: the clock stepped back
    EXPECT_FALSE(timeline.IsUnhandledSlot(3500, 2, new_superframe));
    EXPECT_FALSE(new_superframe);

    // A lower slot after the superframe ended starts a new superframe
    EXPECT_TRUE(timeline.IsUnhandledSlot(11000, 0, new_superframe));
    EXPECT_TRUE(new_superframe);
}

TEST_F(SuperframeTimelineTest, NewSuperframeMovesStartToNow) {
    SuperframeTimeline& timeline = StartedAt(1000);
    timeline.SetLastSlot(9);

    EXPECT_TRUE(timeline.BeginNewSuperframe(11020));

    EXPECT_EQ(timeline.StartTime(), 11020u);
    EXPECT_EQ(timeline.SuperframesCompleted(), 1u);
    EXPECT_EQ(timeline.LastSlot(), 0u);
}

TEST_F(SuperframeTimelineTest, SynchronizedNewSuperframeKeepsPhase) {
    SuperframeTimeline& timeline = StartedAt(1000);
    timeline.SetUpdateStartOnNewSuperframe(false);

    // Requested early: the start time stays
    EXPECT_FALSE(timeline.BeginNewSuperframe(10990));
    EXPECT_EQ(timeline.StartTime(), 1000u);

    // Late: advances by one superframe, not to the current time
    EXPECT_TRUE(timeline.BeginNewSuperframe(11020));
    EXPECT_EQ(timeline.StartTime(), 11000u);
    EXPECT_EQ(timeline.SuperframesCompleted(), 2u);
}

TEST_F(SuperframeTimelineTest, SyncForwardAdjustsStartAndDrift) {
    SuperframeTimeline& timeline = StartedAt(21000);

    // The other node is in slot 3 of a superframe that started at 21300
    auto outcome = timeline.SynchronizeWith(24500, 21300, 3);

    EXPECT_EQ(outcome.kind, SuperframeTimeline::SyncKind::ADJUSTED);
    EXPECT_EQ(outcome.old_start, 21000u);
    EXPECT_EQ(outcome.drift_ms, 300);
    EXPECT_EQ(timeline.StartTime(), 21300u);
    EXPECT_EQ(timeline.LastSlot(), 2u);
    EXPECT_EQ(timeline.CurrentSlot(24500), 3u);
}

TEST_F(SuperframeTimelineTest, SyncBackwardWrapsDriftToPeriod) {
    SuperframeTimeline& timeline = StartedAt(21000);

    // One superframe and 200 ms earlier: the drift is -200 ms, not -10200 ms
    auto outcome = timeline.SynchronizeWith(22000, 10800, 0);

    EXPECT_EQ(outcome.kind, SuperframeTimeline::SyncKind::ADJUSTED);
    EXPECT_EQ(outcome.drift_ms, -200);
    EXPECT_EQ(timeline.StartTime(), 10800u);
    EXPECT_EQ(timeline.LastSlot(), 0u);
    EXPECT_EQ(timeline.CurrentSlot(22000), 1u);
}

TEST_F(SuperframeTimelineTest, SyncWithStartBeforeSlotOffsetUsesExternalStart) {
    SuperframeTimeline& timeline = StartedAt(100);

    auto outcome = timeline.SynchronizeWith(500, 2000, 5);

    EXPECT_EQ(outcome.kind, SuperframeTimeline::SyncKind::EXTERNAL_START);
    EXPECT_EQ(outcome.drift_ms, 0);
    EXPECT_EQ(timeline.StartTime(), 2000u);
    EXPECT_EQ(timeline.LastSlot(), 4u);
}

TEST_F(SuperframeTimelineTest, SyncTooFarInFutureUsesCurrentTime) {
    SuperframeTimeline& timeline = StartedAt(1000);

    auto outcome = timeline.SynchronizeWith(5000, 5000 + kSuperframeMs + 1, 0);

    EXPECT_EQ(outcome.kind, SuperframeTimeline::SyncKind::CURRENT_TIME);
    EXPECT_EQ(timeline.StartTime(), 5000u);
    EXPECT_EQ(timeline.LastSlot(), 0u);
}

TEST_F(SuperframeTimelineTest, ResumeAfterSleepKeepsPhase) {
    SuperframeTimeline timeline(kSlots, kSlotMs);

    // Slept through 3 superframes and 2.5 slots since the known start
    ASSERT_TRUE(timeline.ResumeAt(1000 + 3 * kSuperframeMs + 2500, 1000, kSlots,
                                  kSlotMs, 7));

    EXPECT_EQ(timeline.StartTime(), 1000u + 3 * kSuperframeMs);
    EXPECT_EQ(timeline.SuperframesCompleted(), 10u);
    EXPECT_EQ(timeline.LastSlot(), 2u);
    EXPECT_FALSE(timeline.UpdatesStartOnNewSuperframe());
    EXPECT_FALSE(timeline.Start(40000));
    EXPECT_EQ(timeline.StartTime(), 1000u + 3 * kSuperframeMs);
}

TEST_F(SuperframeTimelineTest, ResumeTakesTheSavedSchedule) {
    SuperframeTimeline timeline(kSlots, kSlotMs);

    ASSERT_TRUE(timeline.ResumeAt(5000, 2000, 4, 500, 0));

    EXPECT_EQ(timeline.TotalSlots(), 4u);
    EXPECT_EQ(timeline.SlotDurationMs(), 500u);
    EXPECT_EQ(timeline.StartTime(), 4000u);
    EXPECT_EQ(timeline.SuperframesCompleted(), 1u);
    EXPECT_EQ(timeline.LastSlot(), 2u);
}

TEST_F(SuperframeTimelineTest, ResumeRejectsInvalidSchedule) {
    SuperframeTimeline& timeline = StartedAt(1000);

    EXPECT_FALSE(timeline.ResumeAt(5000, 1000, 0, kSlotMs, 0));
    EXPECT_FALSE(timeline.ResumeAt(5000, 1000, kSlots, 0, 0));
    EXPECT_FALSE(timeline.ResumeAt(5000, 6000, kSlots, kSlotMs, 0));
    EXPECT_EQ(timeline.StartTime(), 1000u);
    EXPECT_TRUE(timeline.UpdatesStartOnNewSuperframe());
}

TEST_F(SuperframeTimelineTest, ResumeAcrossClockWrap) {
    SuperframeTimeline timeline(kSlots, kSlotMs);
    const uint32_t known_start = 0xFFFFF000u;

    ASSERT_TRUE(
        timeline.ResumeAt(known_start + 1500, known_start, kSlots, kSlotMs, 0));

    EXPECT_EQ(timeline.StartTime(), known_start);
    EXPECT_EQ(timeline.LastSlot(), 1u);
}

TEST_F(SuperframeTimelineTest, ResetForgetsTheEpoch) {
    SuperframeTimeline& timeline = StartedAt(1000);
    timeline.SetUpdateStartOnNewSuperframe(false);
    timeline.BeginNewSuperframe(11000);

    timeline.Reset();

    EXPECT_EQ(timeline.StartTime(), 0u);
    EXPECT_EQ(timeline.SuperframesCompleted(), 0u);
    EXPECT_EQ(timeline.LastSlot(), SuperframeTimeline::kNoSlot);
    EXPECT_TRUE(timeline.Start(20000));
    EXPECT_EQ(timeline.StartTime(), 20000u);
}

TEST_F(SuperframeTimelineTest, NextEventIsTheNextSlotBoundary) {
    SuperframeTimeline& timeline = StartedAt(1000);
    timeline.SetLastSlot(2);

    EXPECT_EQ(timeline.NextEventTimeout(3250), 750u);
    EXPECT_EQ(timeline.NextEventTimeout(3999), 1u);
}

TEST_F(SuperframeTimelineTest, NextEventIsImmediateForAnUnhandledSlot) {
    SuperframeTimeline& timeline = StartedAt(1000);
    timeline.SetLastSlot(2);

    // Slot 3 began and was not handled yet
    EXPECT_EQ(timeline.NextEventTimeout(4100),
              SuperframeTimeline::kMinEventTimeoutMs);
}

TEST_F(SuperframeTimelineTest, NextEventWaitsForTheFirstSlotAfterStart) {
    SuperframeTimeline& timeline = StartedAt(1000);

    // No slot handled yet: waits for the boundary instead of firing at once
    EXPECT_EQ(timeline.NextEventTimeout(1400), 600u);
}

TEST_F(SuperframeTimelineTest, NextEventIsCappedForLongSlots) {
    SuperframeTimeline timeline(4, 60000);
    timeline.Start(0);
    timeline.SetLastSlot(0);

    EXPECT_EQ(timeline.NextEventTimeout(100),
              SuperframeTimeline::kMaxEventTimeoutMs);
}

TEST_F(SuperframeTimelineTest, NextEventAtSuperframeEndWithoutAutoAdvance) {
    SuperframeTimeline& timeline = StartedAt(1000);
    timeline.SetAutoAdvance(false);
    timeline.SetLastSlot(9);

    // Past the end, the slot stays at 9 and the end has been reached
    EXPECT_EQ(timeline.NextEventTimeout(12000),
              SuperframeTimeline::kMinEventTimeoutMs);
}

}  // namespace
}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher
