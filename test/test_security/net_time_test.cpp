/**
 * @file net_time_test.cpp
 * @brief Term rule of a manager and beacon verdict of a member
 */

#include <gtest/gtest.h>

#include "security/net_time.hpp"

namespace loramesher {
namespace security {
namespace {

constexpr uint16_t kNetwork = 0xBEEF;
constexpr uint16_t kOwner = 0x0A01;
constexpr uint16_t kOther = 0x0A02;
constexpr uint32_t kSeen = MakeNetTime(2, 5);

MemberTime Member() {
    MemberTime member;
    member.network_id = kNetwork;
    member.owner = kOwner;
    member.seen = kSeen;
    return member;
}

TEST(NetTimeFields, SplitsTermAndSuperframe) {
    EXPECT_EQ(MakeNetTime(2, 5), 0x00002005u);
    EXPECT_EQ(TermOf(0x00002005u), 2u);
    EXPECT_EQ(SfOf(0x00002005u), 5u);
    EXPECT_EQ(MakeNetTime(kTermMax, kSfMax), 0xFFFFFFFFu);
    EXPECT_EQ(kTermMax, 1048575u);
    EXPECT_EQ(kSfMax, 4095u);
    // Rule T3: one step past sf 4095 is the next term
    EXPECT_EQ(TermOf(MakeNetTime(2, kSfMax) + 1), 3u);
}

// Rule T2. Lean: safe_manager_time_unique, risk_manager_term_in_ram.
TEST(NetTimeTerm, NextTermIsAboveReservedAndFollowed) {
    EXPECT_EQ(NextManagerTerm(0, 0), 1u);
    EXPECT_EQ(NextManagerTerm(7, 3), 8u);
    EXPECT_EQ(NextManagerTerm(3, 7), 8u);
    EXPECT_EQ(NextManagerTerm(7, 7), 8u);
}

// Rule T4. Section 13 test 16. Lean: safe_term_space_never_wraps,
// safe_exhausted_node_refuses_role.
TEST(NetTimeTerm, NoTermAfterTheLast) {
    EXPECT_EQ(NextManagerTerm(kTermMax - 1, 0), kTermMax);
    EXPECT_FALSE(NextManagerTerm(kTermMax, 0).has_value());
    EXPECT_FALSE(NextManagerTerm(0, kTermMax).has_value());
}

// Rule B2, first row
TEST(NetTimeVerdict, AnotherNetworkIsForeign) {
    EXPECT_EQ(JudgeBeacon(Member(), kSeen, kNetwork + 1, kOwner, kSeen + 1),
              BeaconVerdict::kForeign);
}

// Rule B2, second row. Section 13 test 18. Lean: safe_time_never_back2.
// Rule B2: a node does not go back in time. Its clock ran on while it slept
// or missed beacons, and a beacon more than one superframe behind the clock
// is refused. Lean: safe_never_accept_other_time.
TEST(NetTimeVerdict, BeaconBehindTheRunningClockIsRefused) {
    // The clock is 8 superframes past the last beacon followed
    const uint32_t clock = kSeen + 8;
    for (uint32_t time = kSeen; time + 1 < clock; ++time) {
        EXPECT_EQ(JudgeBeacon(Member(), clock, kNetwork, kOwner, time),
                  BeaconVerdict::kRefuse)
            << time;
    }
    // One superframe behind, the clock's own time and the next are followed
    EXPECT_EQ(JudgeBeacon(Member(), clock, kNetwork, kOwner, clock - 1),
              BeaconVerdict::kFollow);
    EXPECT_EQ(JudgeBeacon(Member(), clock, kNetwork, kOwner, clock),
              BeaconVerdict::kFollow);
    EXPECT_EQ(JudgeBeacon(Member(), clock, kNetwork, kOwner, clock + 1),
              BeaconVerdict::kFollow);

    // The time that ran on past the end of the term counts as well: the
    // clock stopped at the last superframe of term 2
    const uint32_t term_end = MakeNetTime(2, kSfMax);
    MemberTime member = Member();
    member.seen = term_end - 3;
    EXPECT_EQ(
        JudgeBeacon(member, term_end, kNetwork, kOwner, term_end, term_end),
        BeaconVerdict::kFollow);
    EXPECT_EQ(JudgeBeacon(member, term_end, kNetwork, kOwner, term_end,
                          static_cast<uint64_t>(term_end) + 5),
              BeaconVerdict::kRefuse);
    // The beacon of the next term at the time the node's count reached is
    // followed. One further ahead than the count allows is held.
    EXPECT_EQ(JudgeBeacon(member, term_end, kNetwork, kOwner, term_end + 5,
                          static_cast<uint64_t>(term_end) + 5),
              BeaconVerdict::kFollow);
    EXPECT_EQ(JudgeBeacon(member, term_end, kNetwork, kOwner, term_end + 7,
                          static_cast<uint64_t>(term_end) + 5),
              BeaconVerdict::kHold);
}

TEST(NetTimeVerdict, LowerTimeIsRefused) {
    EXPECT_EQ(JudgeBeacon(Member(), kSeen, kNetwork, kOwner, kSeen - 1),
              BeaconVerdict::kRefuse);
    EXPECT_EQ(JudgeBeacon(Member(), kSeen + 3, kNetwork, kOwner, kSeen - 1),
              BeaconVerdict::kRefuse);
    // A new owner does not help
    EXPECT_EQ(JudgeBeacon(Member(), kSeen, kNetwork, kOther, kSeen - 1),
              BeaconVerdict::kRefuse);
}

// Rule B2. A beacon of the network time the member follows already gives
// nothing, whoever sends it and whenever. Lean: a beacon of an older or the
// same network time can never count as early (fixed_earlier_beacon_resets
// needs a fresh time).
TEST(NetTimeVerdict, BeaconOfTheTimeAlreadyFollowedIsRefused) {
    EXPECT_EQ(JudgeBeacon(Member(), kSeen, kNetwork, kOwner, kSeen),
              BeaconVerdict::kRefuse);
    EXPECT_EQ(JudgeBeacon(Member(), kSeen + 1, kNetwork, kOwner, kSeen),
              BeaconVerdict::kRefuse);
}

// Rule B2, third row. Lean: safe_ordinary_beacon_followed.
TEST(NetTimeVerdict, OwnersNextBeaconIsFollowed) {
    // The beacon of the next superframe
    EXPECT_EQ(JudgeBeacon(Member(), kSeen, kNetwork, kOwner, kSeen + 1),
              BeaconVerdict::kFollow);
    // After missed beacons the clock ran on
    EXPECT_EQ(JudgeBeacon(Member(), kSeen + 4, kNetwork, kOwner, kSeen + 5),
              BeaconVerdict::kFollow);
}

// Rule B2, fourth row. Lean: safe_one_beacon_changes_nothing.
TEST(NetTimeVerdict, AnotherOwnerAtTheCurrentTimeIsRefused) {
    EXPECT_EQ(JudgeBeacon(Member(), kSeen, kNetwork, kOther, kSeen),
              BeaconVerdict::kRefuse);
    EXPECT_EQ(JudgeBeacon(Member(), kSeen, kNetwork, kOther, kSeen + 1),
              BeaconVerdict::kRefuse);
}

// Rule B2, fifth row. Section 13 test 18. Lean: safe_jump_bounded,
// safe_far_jump_needs_challenge.
TEST(NetTimeVerdict, JumpAboveTheBoundNeedsAJoin) {
    const uint32_t limit = kSeen + 1 + kJumpMax;
    EXPECT_EQ(JudgeBeacon(Member(), kSeen, kNetwork, kOwner, limit + 1),
              BeaconVerdict::kChallenge);
    EXPECT_EQ(JudgeBeacon(Member(), kSeen, kNetwork, kOther, limit + 1),
              BeaconVerdict::kChallenge);
    // At the bound the beacon is only held
    EXPECT_EQ(JudgeBeacon(Member(), kSeen, kNetwork, kOwner, limit),
              BeaconVerdict::kHold);
    EXPECT_EQ(kJumpMax, 65536u);
    // 16 terms
    EXPECT_EQ(kJumpMax >> kSfBits, 16u);
}

// Rule B2, last two rows. Section 13 test 17. Lean:
// safe_one_beacon_changes_nothing, tradeoff_term_change_takes_two_beacons.
TEST(NetTimeVerdict, NewOwnerNeedsTwoBeaconsInARow) {
    MemberTime member = Member();
    const uint32_t new_time = MakeNetTime(3, 0);

    // First beacon of the new term: held
    EXPECT_EQ(JudgeBeacon(member, kSeen, kNetwork, kOther, new_time),
              BeaconVerdict::kHold);
    member.candidate = BeaconCandidate{true, kOther, new_time};

    // The next one of the same owner confirms
    EXPECT_EQ(JudgeBeacon(member, kSeen + 1, kNetwork, kOther, new_time + 1),
              BeaconVerdict::kConfirm);
    // Another owner, or a gap, does not
    EXPECT_EQ(JudgeBeacon(member, kSeen + 1, kNetwork, 0x0A03, new_time + 1),
              BeaconVerdict::kHold);
    EXPECT_EQ(JudgeBeacon(member, kSeen + 1, kNetwork, kOther, new_time + 2),
              BeaconVerdict::kHold);
    // The same beacon again is not a confirmation
    EXPECT_EQ(JudgeBeacon(member, kSeen + 1, kNetwork, kOther, new_time),
              BeaconVerdict::kHold);
}

// The same owner far ahead (a manager that restarted) is held as well
TEST(NetTimeVerdict, SameOwnerInANewTermIsHeldThenConfirmed) {
    MemberTime member = Member();
    const uint32_t new_time = MakeNetTime(3, 0);
    EXPECT_EQ(JudgeBeacon(member, kSeen, kNetwork, kOwner, new_time),
              BeaconVerdict::kHold);
    member.candidate = BeaconCandidate{true, kOwner, new_time};
    EXPECT_EQ(JudgeBeacon(member, kSeen + 1, kNetwork, kOwner, new_time + 1),
              BeaconVerdict::kConfirm);
}

// Rule T3 seen by a member. Section 13 test 15. Lean:
// safe_ordinary_beacon_followed.
TEST(NetTimeVerdict, StepIntoTheNextTermIsAnOrdinaryStep) {
    MemberTime member = Member();
    member.seen = MakeNetTime(2, kSfMax);
    EXPECT_EQ(
        JudgeBeacon(member, member.seen, kNetwork, kOwner, MakeNetTime(3, 0)),
        BeaconVerdict::kFollow);
}

// The clock at the top of the range does not wrap the comparison
TEST(NetTimeVerdict, TopOfTheRangeDoesNotWrap) {
    MemberTime member = Member();
    member.seen = 0xFFFFFFFEu;
    EXPECT_EQ(JudgeBeacon(member, 0xFFFFFFFFu, kNetwork, kOwner, 0xFFFFFFFFu),
              BeaconVerdict::kFollow);
    EXPECT_EQ(JudgeBeacon(member, 0xFFFFFFFFu, kNetwork, kOwner, 0),
              BeaconVerdict::kRefuse);
}

}  // namespace
}  // namespace security
}  // namespace loramesher
