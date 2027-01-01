/**
 * @file slot_plan_test.cpp
 * @brief Unit tests for the superframe band sizing (ComputeSlotPlan).
 */
#include <gtest/gtest.h>

#include "protocols/lora_mesh/services/slot_plan.hpp"
#include "types/configurations/slot_config.hpp"

namespace loramesher {
namespace protocols {
namespace lora_mesh {
namespace {

/// Input of a Network Manager with the default configuration.
SlotPlanInput CreatorInput(uint8_t control_slots, uint8_t network_depth) {
    SlotPlanInput input;
    input.network_creator = true;
    input.control_slots = control_slots;
    input.network_depth = network_depth;
    input.nm_tx_time_ms = 10;
    input.slot_duration_ms = 1000;
    return input;
}

/// Input of a member that heard @p announced_slots in the sync beacon.
SlotPlanInput MemberInput(uint8_t control_slots, uint8_t network_depth,
                          SlotCount announced_slots) {
    SlotPlanInput input;
    input.control_slots = control_slots;
    input.network_depth = network_depth;
    input.announced_slots = announced_slots;
    input.slot_duration_ms = 1000;
    return input;
}

TEST(SlotPlanTest, LoneManagerGetsTheSmallestSuperframe) {
    const SlotPlan plan = ComputeSlotPlan(CreatorInput(1, 0));

    EXPECT_EQ(plan.control_slots, 1u);
    EXPECT_EQ(plan.sync_beacon_slots, 1u);
    EXPECT_EQ(plan.total_data_slots, 2u);
    EXPECT_EQ(plan.discovery_slots, 2u);
    EXPECT_EQ(plan.total_active_slots, 6u);
    EXPECT_EQ(plan.total_superframe_slots, kMinSuperframeSlots);
    EXPECT_EQ(plan.slot_count, kMinSuperframeSlots);
    EXPECT_EQ(plan.sleep_slots, 10u);
    EXPECT_FALSE(plan.active_band_truncated);
}

TEST(SlotPlanTest, SleepFractionSizesAMultiHopNetwork) {
    // 4 sync + 20 control + 40 data + 8 discovery = 72 active slots, and 30 %
    // of the superframe must stay asleep: ceil(72 / 0.7) = 103.
    const SlotPlan plan = ComputeSlotPlan(CreatorInput(20, 3));

    EXPECT_EQ(plan.sync_beacon_slots, 4u);
    EXPECT_EQ(plan.total_data_slots, 40u);
    EXPECT_EQ(plan.discovery_slots, 8u);
    EXPECT_EQ(plan.total_active_slots, 72u);
    EXPECT_EQ(plan.total_superframe_slots, 103u);
    EXPECT_EQ(plan.sleep_slots, 31u);
}

TEST(SlotPlanTest, ChurnMarginSizesTheSuperframeWithoutASleepFraction) {
    SlotPlanInput input = CreatorInput(20, 3);
    input.config.min_sleep_fraction = 0.0f;
    input.config.churn_margin_slots = 5;

    const SlotPlan plan = ComputeSlotPlan(input);

    EXPECT_EQ(plan.total_superframe_slots, 77u);
    EXPECT_EQ(plan.sleep_slots, 5u);
}

TEST(SlotPlanTest, DutyCycleSizesTheSuperframe) {
    // 2 s on air at 1 % needs a 200 s superframe: 200 slots of 1 s.
    SlotPlanInput input = CreatorInput(1, 0);
    input.nm_tx_time_ms = 2000;

    const SlotPlan plan = ComputeSlotPlan(input);

    EXPECT_EQ(plan.total_superframe_slots, 200u);
    EXPECT_FLOAT_EQ(plan.actual_tx_duty_cycle, 0.01f);
}

TEST(SlotPlanTest, SuperframeStopsAtTheBuildLimit) {
    SlotPlanInput input = CreatorInput(1, 0);
    input.nm_tx_time_ms = static_cast<uint32_t>(kMaxSuperframeSlots + 100) * 10;

    const SlotPlan plan = ComputeSlotPlan(input);

    EXPECT_EQ(plan.total_superframe_slots, kMaxSuperframeSlots);
    EXPECT_EQ(plan.slot_count, kMaxSuperframeSlots);
    EXPECT_GT(plan.actual_tx_duty_cycle, 0.01f);
}

TEST(SlotPlanTest, SuperframeStopsAtTheConfiguredLimit) {
    SlotPlanInput input = CreatorInput(20, 3);
    input.config.max_superframe_slots = 64;

    const SlotPlan plan = ComputeSlotPlan(input);

    EXPECT_EQ(plan.total_active_slots, 72u);
    EXPECT_EQ(plan.total_superframe_slots, 64u);
    EXPECT_EQ(plan.slot_count, 64u);
    EXPECT_EQ(plan.sleep_slots, 0u);
    EXPECT_TRUE(plan.active_band_truncated);
}

TEST(SlotPlanTest, DataBandStopsAtItsCeiling) {
    SlotPlanInput input = CreatorInput(60, 0);
    input.config.max_network_nodes = 60;

    const SlotPlan plan = ComputeSlotPlan(input);

    EXPECT_EQ(plan.total_data_slots, input.config.max_data_slots);
}

TEST(SlotPlanTest, MemberTakesTheAnnouncedSuperframe) {
    const SlotPlan plan = ComputeSlotPlan(MemberInput(3, 1, 40));

    EXPECT_EQ(plan.total_superframe_slots, 40u);
    EXPECT_EQ(plan.slot_count, 40u);
    // 2 sync + 3 control + 6 data + 4 discovery
    EXPECT_EQ(plan.total_active_slots, 15u);
    EXPECT_EQ(plan.sleep_slots, 25u);
    EXPECT_FLOAT_EQ(plan.actual_tx_duty_cycle, 0.0f);
}

TEST(SlotPlanTest, MemberFollowsAnAnnouncedSuperframeBelowItsOwnMinimum) {
    // 3 sync + 3 control + 6 data + 6 discovery in a 15-slot superframe
    const SlotPlan plan = ComputeSlotPlan(MemberInput(3, 2, 15));

    ASSERT_LT(15u, kMinSuperframeSlots);
    EXPECT_EQ(plan.total_superframe_slots, 15u);
    EXPECT_EQ(plan.slot_count, 15u);
    EXPECT_TRUE(plan.active_band_truncated);
}

TEST(SlotPlanTest, MemberWithoutABeaconUsesTheSmallestSuperframe) {
    const SlotPlan plan = ComputeSlotPlan(MemberInput(1, 0, 0));

    EXPECT_EQ(plan.slot_count, kMinSuperframeSlots);
}

TEST(SlotPlanTest, MemberReportsBandsThatDoNotFit) {
    // 4 sync + 50 control + 100 data + 8 discovery in a 20-slot superframe
    const SlotPlan plan = ComputeSlotPlan(MemberInput(50, 3, 20));

    EXPECT_EQ(plan.total_active_slots, 162u);
    EXPECT_EQ(plan.slot_count, 20u);
    EXPECT_EQ(plan.sleep_slots, 0u);
    EXPECT_TRUE(plan.active_band_truncated);
}

TEST(SlotPlanTest, CreatorKeepsALargerAnnouncedSuperframe) {
    SlotPlanInput input = CreatorInput(1, 0);
    input.announced_slots = 120;

    const SlotPlan plan = ComputeSlotPlan(input);

    EXPECT_EQ(plan.total_superframe_slots, kMinSuperframeSlots);
    EXPECT_EQ(plan.slot_count, 120u);
}

TEST(SlotPlanTest, AnnouncedSuperframeNeverExceedsTheBuildLimit) {
    const SlotPlan plan = ComputeSlotPlan(MemberInput(1, 0, 0xFFFF));

    EXPECT_EQ(plan.slot_count, kMaxSuperframeSlots);
}

TEST(SlotPlanTest, EveryLayoutParameterIsConfigurable) {
    SlotPlanInput input = CreatorInput(2, 1);
    input.nm_tx_time_ms = 0;
    input.config.default_data_slots = 1;
    input.config.discovery_slots_per_hop = 1;
    input.config.min_sleep_fraction = 0.0f;
    input.config.churn_margin_slots = 0;
    input.config.min_superframe_slots = 4;

    const SlotPlan plan = ComputeSlotPlan(input);

    // 2 sync + 2 control + 2 data + 2 discovery
    EXPECT_EQ(plan.total_data_slots, 2u);
    EXPECT_EQ(plan.discovery_slots, 2u);
    EXPECT_EQ(plan.total_active_slots, 8u);
    EXPECT_EQ(plan.total_superframe_slots, 8u);
    EXPECT_EQ(plan.sleep_slots, 0u);
}

TEST(SlotConfigTest, SanitizedClampsEveryValueToItsRange) {
    SlotConfig config;
    config.churn_margin_slots = 200;
    config.target_duty_cycle = 0.0f;
    config.min_sleep_fraction = 1.5f;
    config.max_superframe_slots = 0xFFFF;
    config.min_superframe_slots = 0xFFFF;

    const SlotConfig sanitized = config.Sanitized();

    EXPECT_EQ(sanitized.churn_margin_slots, SlotConfig::kMaxChurnMarginSlots);
    EXPECT_FLOAT_EQ(sanitized.target_duty_cycle, 0.001f);
    EXPECT_FLOAT_EQ(sanitized.min_sleep_fraction, 0.9f);
    EXPECT_EQ(sanitized.max_superframe_slots, kMaxSuperframeSlots);
    EXPECT_EQ(sanitized.min_superframe_slots, kMaxSuperframeSlots);
}

TEST(SlotConfigTest, SanitizedKeepsValidValues) {
    const SlotConfig config;

    EXPECT_EQ(config.Sanitized(), config);
}

}  // namespace
}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher
