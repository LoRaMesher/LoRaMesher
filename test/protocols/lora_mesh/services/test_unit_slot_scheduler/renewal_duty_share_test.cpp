/**
 * @file renewal_duty_share_test.cpp
 * @brief Unit tests for the share of time on air the plan keeps for the
 *        manager's renewal answers (RenewalDutyShare).
 */
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>

#include "protocols/lora_mesh/services/slot_plan.hpp"
#include "types/configurations/slot_config.hpp"

namespace loramesher {
namespace protocols {
namespace lora_mesh {
namespace {

// At least 6250 slot times between two renewals of one member: 10 members
// are answered with one frame of 100 ms each in 6250 slots of 250 ms
TEST(RenewalDutyShareTest, ShareIsTheAnswerAirtimeOverTheRenewalPeriod) {
    EXPECT_EQ(kRenewalPeriodSlots, 6250u);
    const auto toa = [](uint8_t) {
        return uint32_t{100};
    };

    EXPECT_FLOAT_EQ(RenewalDutyShare(11, 250, toa),
                    10.0f * 100.0f / (6250.0f * 250.0f));
    EXPECT_FLOAT_EQ(RenewalDutyShare(1, 250, toa), 0.0f);
    EXPECT_FLOAT_EQ(RenewalDutyShare(0, 250, toa), 0.0f);
    EXPECT_FLOAT_EQ(RenewalDutyShare(11, 0, toa), 0.0f);
}

// The answer is the largest join frame with a key: 25 bytes
TEST(RenewalDutyShareTest, AnswerHasTheSizeOfTheLastHopOfAJoinAnswer) {
    uint8_t asked = 0;
    RenewalDutyShare(2, 250, [&asked](uint8_t size) {
        asked = size;
        return uint32_t{1};
    });
    EXPECT_EQ(asked, 25u);
}

SlotPlanInput ManagerInput(uint32_t tx_time_ms) {
    SlotPlanInput input;
    input.network_creator = true;
    input.control_slots = 1;
    input.nm_tx_time_ms = tx_time_ms;
    input.slot_duration_ms = 1000;
    return input;
}

// 2 s on air at 1 % needs 200 slots of 1 s. With 0.2 % kept for renewal
// answers the frames of the superframe have 0.8 %: 250 slots, or one more
// by the rounding of the share.
TEST(SlotPlanReserveTest, ReservedShareLengthensTheSuperframe) {
    SlotPlanInput input = ManagerInput(2000);
    EXPECT_EQ(ComputeSlotPlan(input).total_superframe_slots, 200u);

    input.reserved_duty_cycle = 0.002f;
    const SlotPlan plan = ComputeSlotPlan(input);

    EXPECT_GE(plan.total_superframe_slots, 250u);
    EXPECT_LE(plan.total_superframe_slots, 251u);
    EXPECT_FLOAT_EQ(plan.reserved_duty_cycle, 0.002f);
    // The planned share holds the reserve: 0.8 % and 0.2 %
    EXPECT_LE(plan.actual_tx_duty_cycle, 0.01f);
    EXPECT_NEAR(plan.actual_tx_duty_cycle, 0.01f, 5e-5f);
}

// A reserve as large as the target leaves nothing for the superframe: it
// is as long as the build allows and the plan reports a share over target
TEST(SlotPlanReserveTest, ReserveAsLargeAsTheTargetGivesTheLongestSuperframe) {
    SlotPlanInput input = ManagerInput(2000);
    input.reserved_duty_cycle = 0.01f;

    const SlotPlan plan = ComputeSlotPlan(input);

    EXPECT_EQ(plan.total_superframe_slots,
              std::min<SlotCount>(input.config.max_superframe_slots,
                                  static_cast<SlotCount>(kMaxSuperframeSlots)));
    EXPECT_GT(plan.actual_tx_duty_cycle, 0.01f);
}

// A superframe of more than 195 slots has no renewal turns: its members
// renew every 9375 slot times and the plan keeps two thirds of the share
TEST(SlotPlanReserveTest, LongSuperframeKeepsTheShareOfTheLatePeriod) {
    EXPECT_EQ(kRenewalLatePeriodSlots, 9375u);
    EXPECT_EQ(kRenewalTurnsMaxSuperframeSlots, 195u);
    const SlotPlan plan =
        ComputeSlotPlanWithRenewals(ManagerInput(2000), 0.003f);

    EXPECT_GT(plan.total_superframe_slots, 195u);
    EXPECT_FLOAT_EQ(plan.reserved_duty_cycle, 0.002f);
}

// 1 s on air at 1 % needs 100 slots: turns fit, members renew from half
// of their budget on and the plan keeps the whole share
TEST(SlotPlanReserveTest, ShortSuperframeKeepsTheShareOfTheShortPeriod) {
    const SlotPlan plan =
        ComputeSlotPlanWithRenewals(ManagerInput(1000), 0.003f);

    EXPECT_LE(plan.total_superframe_slots, 195u);
    EXPECT_GT(plan.total_superframe_slots, 100u);
    EXPECT_FLOAT_EQ(plan.reserved_duty_cycle, 0.003f);
}

TEST(SlotPlanReserveTest, NoShareGivesThePlainPlan) {
    const SlotPlan plain = ComputeSlotPlan(ManagerInput(2000));
    const SlotPlan plan = ComputeSlotPlanWithRenewals(ManagerInput(2000), 0.0f);
    EXPECT_EQ(plan.total_superframe_slots, plain.total_superframe_slots);
    EXPECT_FLOAT_EQ(plan.reserved_duty_cycle, 0.0f);
}

// A member follows the announced superframe and plans no share
TEST(SlotPlanReserveTest, MemberPlansNoReserve) {
    SlotPlanInput input;
    input.control_slots = 2;
    input.announced_slots = 40;
    input.slot_duration_ms = 1000;
    input.reserved_duty_cycle = 0.002f;

    const SlotPlan plan = ComputeSlotPlan(input);

    EXPECT_EQ(plan.total_superframe_slots, 40u);
    EXPECT_FLOAT_EQ(plan.reserved_duty_cycle, 0.0f);
    EXPECT_FLOAT_EQ(plan.actual_tx_duty_cycle, 0.0f);
}

}  // namespace
}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher
