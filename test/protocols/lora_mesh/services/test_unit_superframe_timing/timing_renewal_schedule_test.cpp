/**
 * @file timing_renewal_schedule_test.cpp
 * @brief Tests of the superframes in which a member asks for a new timing
 * proof
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <vector>

#include "protocols/lora_mesh/services/timing_renewal_schedule.hpp"
#include "security/timing_bound.hpp"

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
std::vector<uint32_t> RequestSuperframes(uint16_t address,
                                         uint32_t superframes) {
    TimingRenewalSchedule schedule;
    std::vector<uint32_t> sent;
    for (uint32_t i = 0; i < superframes; ++i) {
        if (schedule.RequestNow()) {
            schedule.RequestSent(address);
            sent.push_back(i);
        }
    }
    return sent;
}

/**
 * @brief Two members whose renewal falls due at the same beacon and whose
 * requests get no answer send the first request together and then stop
 * meeting every time. The addresses are those of two boards whose requests
 * met on the air. Lean: not modelled.
 */
TEST(TimingRenewalScheduleTest, MembersDueTogetherDoNotKeepMeeting) {
    const std::vector<uint32_t> first = RequestSuperframes(0x7984, 120);
    const std::vector<uint32_t> second = RequestSuperframes(0x34DC, 120);
    ASSERT_GE(first.size(), 15u);
    ASSERT_GE(second.size(), 15u);
    EXPECT_EQ(first[0], 0u);
    EXPECT_EQ(second[0], 0u);
    size_t together = 0;
    for (uint32_t superframe : first) {
        for (uint32_t other : second) {
            together += superframe == other ? 1 : 0;
        }
    }
    EXPECT_LT(together * 2, first.size());
    // Among sixteen members that fall due together no later superframe
    // carries the requests of all of them
    std::vector<uint32_t> per_superframe(120, 0);
    for (uint16_t i = 0; i < 16; ++i) {
        for (uint32_t superframe : RequestSuperframes(
                 static_cast<uint16_t>(0x1001 + i * 0x0111), 120)) {
            ++per_superframe[superframe];
        }
    }
    EXPECT_EQ(per_superframe[0], 16u);
    for (size_t i = 1; i < per_superframe.size(); ++i) {
        EXPECT_LT(per_superframe[i], 12u) << i;
    }
}

/**
 * @brief Two requests of one renewal are at least kRetrySuperframes apart
 * and at most the spread more, and the wait is the one RetrySpread() names.
 * Lean: not modelled.
 */
TEST(TimingRenewalScheduleTest, WaitsStayInsideTheirLimits) {
    for (uint16_t address : {0x0001, 0x006C, 0x7984, 0x34DC, 0xFFFE}) {
        const std::vector<uint32_t> sent = RequestSuperframes(address, 200);
        ASSERT_GE(sent.size(), 2u);
        EXPECT_EQ(sent[0], 0u);
        for (size_t i = 1; i < sent.size(); ++i) {
            const uint32_t gap = sent[i] - sent[i - 1];
            EXPECT_GE(gap, TimingRenewalSchedule::kRetrySuperframes);
            EXPECT_LT(gap, TimingRenewalSchedule::kRetrySuperframes +
                               TimingRenewalSchedule::kRetrySpreadSuperframes);
            EXPECT_EQ(gap, TimingRenewalSchedule::kRetrySuperframes +
                               TimingRenewalSchedule::RetrySpread(
                                   address, static_cast<uint32_t>(i - 1)));
        }
    }
}

/**
 * @brief After a request the node stays awake for kAwakeSuperframes, and
 * an answer or the end of the renewal lets the next renewal ask at once.
 * Lean: not modelled.
 */
TEST(TimingRenewalScheduleTest, AwakeAfterARequestAndClearedByAnAnswer) {
    TimingRenewalSchedule schedule;
    EXPECT_FALSE(schedule.pending());
    EXPECT_FALSE(schedule.StayAwake());
    ASSERT_TRUE(schedule.RequestNow());
    schedule.RequestSent(0x7984);
    EXPECT_TRUE(schedule.pending());
    // The superframe of the request and the next one
    EXPECT_TRUE(schedule.StayAwake());
    EXPECT_FALSE(schedule.RequestNow());
    EXPECT_TRUE(schedule.StayAwake());
    EXPECT_FALSE(schedule.RequestNow());
    EXPECT_FALSE(schedule.StayAwake());
    EXPECT_TRUE(schedule.pending());

    schedule.Reset();
    EXPECT_FALSE(schedule.pending());
    EXPECT_FALSE(schedule.StayAwake());
    EXPECT_TRUE(schedule.RequestNow());
}

/// Slot duration of the networks below (ms)
constexpr uint32_t kSlotMs = 1000;

/// How a member repeats a request that got no answer
enum class Repeats {
    kInOwnTurn,     ///< In its turn while turns are in use
    kAfterTheWait,  ///< After the wait it draws, whatever the turn
};

/**
 * @brief One member of a network of awake nodes: its timing budget and its
 * requests, decided as NetworkService::RenewTimingBudgetIfDue() does
 */
struct Member {
    uint16_t address = 0;
    uint32_t control_slot = 0;
    /// Superframe of the network in which the member got its timing proof
    uint32_t joined = 0;
    /// Answers the member does not get before one reaches it
    uint32_t answers_lost = 0;

    security::TimingState timing;
    uint32_t superframes_since_proof = 0;
    TimingRenewalSchedule schedule;
    std::vector<uint32_t> requests;  ///< Network times of its requests
    bool renewed = false;
    bool spent = false;

    /**
     * @brief The member hears the beacon of @p net_time
     *
     * @return true when it sends a request in this superframe
     */
    bool Beacon(uint32_t net_time, uint32_t superframe_slots,
                uint32_t node_count, Repeats repeats) {
        if (net_time <= joined || renewed || spent) {
            return false;
        }
        const uint32_t step_us =
            security::ClockDriftUs(superframe_slots * kSlotMs, 0, 0);
        if (security::TimingBudgetSpent(timing, step_us, kSlotMs)) {
            spent = true;
            return false;
        }
        timing.drift_us += step_us;
        ++superframes_since_proof;
        if (!security::TimingRenewalWanted(timing, kSlotMs)) {
            return false;
        }
        if (!schedule.pending() && !security::TimingRenewalAskNow(
                                       timing, kSlotMs, net_time, control_slot,
                                       superframes_since_proof)) {
            return false;
        }
        const security::RenewalTurn turn =
            repeats == Repeats::kInOwnTurn
                ? security::TimingRenewalTurn(timing, kSlotMs, net_time,
                                              control_slot, node_count,
                                              superframes_since_proof)
                : security::RenewalTurn::kNoTurns;
        if (!schedule.RequestNow(turn)) {
            return false;
        }
        schedule.RequestSent(address);
        requests.push_back(net_time);
        return true;
    }

    /// The request of this superframe was the only one on the air
    void RequestHeard() {
        if (answers_lost > 0) {
            --answers_lost;
            return;
        }
        renewed = true;
        schedule.Reset();
    }
};

/**
 * @brief Runs a network until three quarters of the budget of its members
 * are used
 *
 * Two requests of one superframe meet on the air and neither is answered.
 *
 * @return Superframes in which two or more members sent a request
 */
uint32_t RunUntilThreeQuarters(std::vector<Member>& members,
                               uint32_t superframe_slots, uint32_t node_count,
                               Repeats repeats) {
    const uint32_t superframes =
        3 *
        security::SuperframesPerRenewal(security::kAwakeClockTolerancePpm,
                                        superframe_slots) /
        4;
    uint32_t met = 0;
    for (uint32_t net_time = 1; net_time <= superframes; ++net_time) {
        std::vector<Member*> senders;
        for (Member& member : members) {
            if (member.Beacon(net_time, superframe_slots, node_count,
                              repeats)) {
                senders.push_back(&member);
            }
        }
        if (senders.size() == 1) {
            senders[0]->RequestHeard();
        } else if (senders.size() > 1) {
            ++met;
        }
    }
    return met;
}

/// A network of 16 nodes: the manager and 15 members that joined within
/// three superframes. The member with control slot 3 hears the manager
/// badly and loses the answers to its first three requests.
std::vector<Member> SixteenNodesOneWeakLink() {
    std::vector<Member> members;
    for (uint32_t control_slot = 1; control_slot < 16; ++control_slot) {
        Member member;
        member.address = static_cast<uint16_t>(0x1001 + control_slot * 0x0111);
        member.control_slot = control_slot;
        member.joined = control_slot % 3;
        member.answers_lost = control_slot == 3 ? 3 : 0;
        members.push_back(member);
    }
    return members;
}

/**
 * @brief Sixteen nodes with a superframe of 40 slots of 1 s, one member on
 * a weak link. Repeated after the wait alone, its request goes out in the
 * superframe of another member's first request, both are lost and that
 * member has to repeat too. Repeated in the member's own turn, no request
 * of the network meets another, only the member on the weak link repeats,
 * and every member is renewed before three quarters of the budget. Lean:
 * not modelled.
 */
TEST(TimingRenewalScheduleTest, RepeatedRequestKeepsOffTheTurnsOfOthers) {
    const uint32_t kSuperframeSlots = 40;

    std::vector<Member> waits = SixteenNodesOneWeakLink();
    EXPECT_GT(RunUntilThreeQuarters(waits, kSuperframeSlots, 16,
                                    Repeats::kAfterTheWait),
              0u);
    uint32_t repeated = 0;
    for (const Member& member : waits) {
        repeated += member.requests.size() > 1 ? 1 : 0;
    }
    EXPECT_GT(repeated, 1u);

    std::vector<Member> turns = SixteenNodesOneWeakLink();
    EXPECT_EQ(
        RunUntilThreeQuarters(turns, kSuperframeSlots, 16, Repeats::kInOwnTurn),
        0u);
    for (const Member& member : turns) {
        EXPECT_TRUE(member.renewed) << member.control_slot;
        EXPECT_EQ(member.requests.size(), member.control_slot == 3 ? 4u : 1u)
            << member.control_slot;
        for (size_t i = 0; i < member.requests.size(); ++i) {
            EXPECT_TRUE(security::IsRenewalTurn(member.requests[i],
                                                member.control_slot));
            if (i > 0) {
                EXPECT_EQ(member.requests[i] - member.requests[i - 1],
                          security::kRenewalTurns);
            }
        }
    }
}

/**
 * @brief Above 16 nodes two members have the same turn for the first
 * request: 32 nodes, control slots 5 and 21. Two that joined in the same
 * superframe send their first requests together. Each repeats in its own
 * superframe of a round of 32, so the two repetitions do not meet, whatever
 * the addresses are, and both are renewed after two requests. Lean: not
 * modelled.
 */
TEST(TimingRenewalScheduleTest, MembersWithTheSameTurnPart) {
    EXPECT_EQ(security::RenewalRepeatRound(0), 16u);
    EXPECT_EQ(security::RenewalRepeatRound(2), 16u);
    EXPECT_EQ(security::RenewalRepeatRound(16), 16u);
    EXPECT_EQ(security::RenewalRepeatRound(17), 32u);
    EXPECT_EQ(security::RenewalRepeatRound(32), 32u);
    EXPECT_EQ(security::RenewalRepeatRound(33), 48u);
    EXPECT_EQ(security::RenewalRepeatRound(255), 256u);

    for (uint16_t pair = 0; pair < 64; ++pair) {
        std::vector<Member> members(2);
        members[0].address = static_cast<uint16_t>(0x1001 + pair * 0x0111);
        members[0].control_slot = 5;
        members[1].address = static_cast<uint16_t>(0x34DC + pair * 0x0235);
        members[1].control_slot = 21;
        EXPECT_EQ(RunUntilThreeQuarters(members, 40, 32, Repeats::kInOwnTurn),
                  1u)
            << pair;
        for (const Member& member : members) {
            EXPECT_TRUE(member.renewed) << pair;
            ASSERT_EQ(member.requests.size(), 2u) << pair;
            EXPECT_EQ(member.requests[0], members[0].requests[0]);
            EXPECT_EQ(member.requests[1] % 32, member.control_slot);
        }
        EXPECT_NE(members[0].requests[1], members[1].requests[1]);
    }
}

/**
 * @brief Requests a member sends before its budget ends when none is
 * answered
 *
 * @param superframe_slots Slots of 1 s in a superframe
 * @param control_slot Control slot index of the member
 * @param node_count Nodes of the network
 * @param joined Superframe of the proof, which sets where the turns lie
 */
size_t RequestsBeforeTheBudgetEnds(uint32_t superframe_slots,
                                   uint32_t control_slot, uint32_t node_count,
                                   uint32_t joined, uint16_t address) {
    Member member;
    member.address = address;
    member.control_slot = control_slot;
    member.joined = joined;
    for (uint32_t net_time = joined + 1; !member.spent; ++net_time) {
        member.Beacon(net_time, superframe_slots, node_count,
                      Repeats::kInOwnTurn);
    }
    return member.requests.size();
}

/**
 * @brief A member whose requests are never answered sends at least three
 * before its budget ends, for every superframe length that uses turns (up
 * to 195 slots), every place of the turns against the proof, and 16 to 255
 * nodes. Lean: not modelled.
 */
TEST(TimingRenewalScheduleTest, ThreeRequestsFitEveryBudgetWithTurns) {
    std::map<uint32_t, size_t> fewest;
    for (uint32_t slots = 16; slots <= 195; ++slots) {
        size_t least = SIZE_MAX;
        for (uint32_t node_count : {16u, 32u, 64u, 255u}) {
            for (uint32_t joined = 0; joined < security::kRenewalTurns;
                 ++joined) {
                for (uint16_t address : {0x1001, 0x7984, 0x34DC, 0xFFFE}) {
                    least = std::min(
                        least, RequestsBeforeTheBudgetEnds(slots, 3, node_count,
                                                           joined, address));
                }
            }
        }
        EXPECT_GE(least, 3u) << slots;
        fewest[slots] = least;
    }
    // The 16 boards of the testbed (38.7 to 42.3 s with 1 s slots) and
    // LOW_LATENCY with 10 nodes
    EXPECT_GE(fewest[39], 13u);
    EXPECT_GE(fewest[43], 13u);
    EXPECT_GE(fewest[118], 6u);
}

}  // namespace
}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher

#endif  // ARDUINO
