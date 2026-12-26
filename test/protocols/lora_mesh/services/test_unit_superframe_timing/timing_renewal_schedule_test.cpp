/**
 * @file timing_renewal_schedule_test.cpp
 * @brief Tests of the superframes in which a member asks for a new timing
 * proof
 */

#include <gtest/gtest.h>

#include <vector>

#include "protocols/lora_mesh/services/timing_renewal_schedule.hpp"

#ifdef ARDUINO

TEST(TimingRenewalScheduleTest, SkipOnArduino) {
    GTEST_SKIP();
}

#else

namespace loramesher {
namespace protocols {
namespace lora_mesh {
namespace {

/// The superframes, of @p superframes, in which a member whose renewal is
/// due from superframe 0 on and never answered sends a request
std::vector<uint32_t> RequestSuperframes(uint16_t address, uint32_t boot_tick,
                                         uint32_t superframes) {
    constexpr uint32_t kSuperframeMs = 38700;
    TimingRenewalSchedule schedule;
    std::vector<uint32_t> sent;
    for (uint32_t i = 0; i < superframes; ++i) {
        const uint32_t tick = boot_tick + i * kSuperframeMs;
        if (schedule.RequestNow(address, tick)) {
            schedule.RequestSent(address, tick);
            sent.push_back(i);
        }
    }
    return sent;
}

/**
 * @brief Two members whose renewal falls due at the same beacon and whose
 * requests get no answer do not send in the same superframe every time.
 * The addresses and tick counters are those of two boards that met on the
 * air. Lean: not modelled.
 */
TEST(TimingRenewalScheduleTest, MembersDueTogetherDoNotKeepMeeting) {
    const std::vector<uint32_t> first =
        RequestSuperframes(0x7984, 8457217, 120);
    const std::vector<uint32_t> second =
        RequestSuperframes(0x34DC, 8416072, 120);
    ASSERT_GE(first.size(), 15u);
    ASSERT_GE(second.size(), 15u);
    size_t together = 0;
    for (uint32_t superframe : first) {
        for (uint32_t other : second) {
            together += superframe == other ? 1 : 0;
        }
    }
    EXPECT_LT(together * 2, first.size());
    // Among sixteen members that fall due together no superframe carries
    // the requests of all of them
    std::vector<uint32_t> per_superframe(120, 0);
    for (uint16_t i = 0; i < 16; ++i) {
        for (uint32_t superframe :
             RequestSuperframes(static_cast<uint16_t>(0x1001 + i * 0x0111),
                                1000 + i * 977, 120)) {
            ++per_superframe[superframe];
        }
    }
    for (uint32_t count : per_superframe) {
        EXPECT_LT(count, 12u);
    }
}

/**
 * @brief The first request leaves within the spread, two requests of one
 * renewal are at least kRetrySuperframes apart and at most the spread
 * more. Lean: not modelled.
 */
TEST(TimingRenewalScheduleTest, WaitsStayInsideTheirLimits) {
    for (uint16_t address : {0x0001, 0x006C, 0x7984, 0x34DC, 0xFFFE}) {
        const std::vector<uint32_t> sent =
            RequestSuperframes(address, address * 31u, 200);
        ASSERT_GE(sent.size(), 2u);
        EXPECT_LT(sent[0], TimingRenewalSchedule::kFirstSpreadSuperframes);
        for (size_t i = 1; i < sent.size(); ++i) {
            const uint32_t gap = sent[i] - sent[i - 1];
            EXPECT_GE(gap, TimingRenewalSchedule::kRetrySuperframes);
            EXPECT_LT(gap, TimingRenewalSchedule::kRetrySuperframes +
                               TimingRenewalSchedule::kRetrySpreadSuperframes);
        }
    }
}

/**
 * @brief After a request the node stays awake for kAwakeSuperframes, and
 * an answer or the end of the renewal clears everything. Lean: not
 * modelled.
 */
TEST(TimingRenewalScheduleTest, AwakeAfterARequestAndClearedByAnAnswer) {
    TimingRenewalSchedule schedule;
    EXPECT_FALSE(schedule.pending());
    EXPECT_FALSE(schedule.StayAwake());
    uint32_t tick = 5000;
    while (!schedule.RequestNow(0x7984, tick)) {
        EXPECT_FALSE(schedule.StayAwake());
        tick += 38700;
    }
    schedule.RequestSent(0x7984, tick);
    EXPECT_TRUE(schedule.pending());
    // The superframe of the request and the next one
    EXPECT_TRUE(schedule.StayAwake());
    EXPECT_FALSE(schedule.RequestNow(0x7984, tick + 38700));
    EXPECT_TRUE(schedule.StayAwake());
    EXPECT_FALSE(schedule.RequestNow(0x7984, tick + 2 * 38700));
    EXPECT_FALSE(schedule.StayAwake());
    EXPECT_TRUE(schedule.pending());

    schedule.Reset();
    EXPECT_FALSE(schedule.pending());
    EXPECT_FALSE(schedule.StayAwake());
}

}  // namespace
}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher

#endif  // ARDUINO
