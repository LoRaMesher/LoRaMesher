/**
 * @file time_gate_test.cpp
 * @brief Marks, windows, floor, lock and check cap of one node
 */

#include <gtest/gtest.h>

#include "security/build_options.hpp"
#include "security/time_gate.hpp"

#if LORAMESHER_ENABLE_AUTHENTICATED_MODE

namespace loramesher {
namespace security {
namespace {

constexpr uint32_t kSeen = MakeNetTime(2, 5);

/// A joined, synchronised node whose last beacon carried kSeen
TimeGate JoinedGate() {
    TimeGate gate;
    gate.set_seen(kSeen);
    gate.set_floor(kSeen);
    gate.set_joined(true);
    gate.set_synced(true);
    return gate;
}

// Rule S3.1 and rule S7. Lean: risk_slot_capture_without_lock.
TEST(TimeGateSeal, LockedNodeSealsNothing) {
    TimeGate gate = JoinedGate();
    gate.set_locked(true);
    EXPECT_EQ(gate.CheckSeal(FrameKind::kOrdinary, Stamp{kSeen, 3}),
              GateVerdict::kLocked);
    EXPECT_EQ(gate.CheckSeal(FrameKind::kElection, Stamp{kSeen, 3}),
              GateVerdict::kLocked);
    EXPECT_EQ(gate.CheckSeal(FrameKind::kJoinRequest, Stamp{kSeen, 3}),
              GateVerdict::kLocked);
    gate.set_locked(false);
    EXPECT_EQ(gate.CheckSeal(FrameKind::kOrdinary, Stamp{kSeen, 3}),
              GateVerdict::kAllowed);
}

// Rule S3.2. Lean: safe_nothing_passes_before_beacon, risk_slot_clock_far_ahead.
TEST(TimeGateSeal, NeedsABeaconAndStaysInsideTheWindow) {
    TimeGate gate = JoinedGate();
    gate.set_synced(false);
    EXPECT_EQ(gate.CheckSeal(FrameKind::kOrdinary, Stamp{kSeen, 3}),
              GateVerdict::kNotSynced);
    gate.set_synced(true);

    EXPECT_EQ(
        gate.CheckSeal(FrameKind::kOrdinary, Stamp{kSeen + kTimeWindow, 3}),
        GateVerdict::kAllowed);
    EXPECT_EQ(
        gate.CheckSeal(FrameKind::kOrdinary, Stamp{kSeen + kTimeWindow + 1, 3}),
        GateVerdict::kOutsideWindow);
}

// Section 13 test 10. Lean: tradeoff_window_one_blocks_election.
TEST(TimeGateSeal, ElectionFramesHaveTheLongWindow) {
    TimeGate gate = JoinedGate();
    // The floor of a node that joined long ago is far below
    gate.set_floor(0);
    // Two beacons missed: no data
    EXPECT_EQ(gate.CheckSeal(FrameKind::kOrdinary, Stamp{kSeen + 2, 3}),
              GateVerdict::kOutsideWindow);
    // The election frame is still sealed, up to 16 superframes
    EXPECT_EQ(gate.CheckSeal(FrameKind::kElection, Stamp{kSeen + 2, 3}),
              GateVerdict::kAllowed);
    EXPECT_EQ(
        gate.CheckSeal(FrameKind::kElection, Stamp{kSeen + kElectionWindow, 3}),
        GateVerdict::kAllowed);
    EXPECT_EQ(gate.CheckSeal(FrameKind::kElection,
                             Stamp{kSeen + kElectionWindow + 1, 3}),
              GateVerdict::kOutsideWindow);
    EXPECT_EQ(kElectionWindow, 16u);
    EXPECT_EQ(kTimeWindow, 1u);
}

// Rule S3.3 and rules J2, J6
TEST(TimeGateSeal, NeedsAJoinAndTheFloor) {
    TimeGate gate = JoinedGate();
    gate.set_joined(false);
    EXPECT_EQ(gate.CheckSeal(FrameKind::kOrdinary, Stamp{kSeen, 3}),
              GateVerdict::kNotJoined);
    EXPECT_EQ(gate.CheckSeal(FrameKind::kElection, Stamp{kSeen, 3}),
              GateVerdict::kNotJoined);
    // The join request of the node itself is the exception
    EXPECT_EQ(gate.CheckSeal(FrameKind::kJoinRequest, Stamp{kSeen, 3}),
              GateVerdict::kAllowed);

    gate.set_joined(true);
    gate.set_floor(kSeen + 1);
    EXPECT_EQ(gate.CheckSeal(FrameKind::kOrdinary, Stamp{kSeen, 3}),
              GateVerdict::kBelowFloor);
    EXPECT_EQ(gate.CheckSeal(FrameKind::kOrdinary, Stamp{kSeen + 1, 0}),
              GateVerdict::kAllowed);
}

// The election floor is floor + kElectionWindow - kTimeWindow
TEST(TimeGateSeal, ElectionFloorLiesAboveTheOrdinaryFloor) {
    TimeGate gate = JoinedGate();
    gate.set_floor(kSeen);
    EXPECT_EQ(gate.FloorOf(FrameKind::kOrdinary), kSeen);
    EXPECT_EQ(gate.FloorOf(FrameKind::kElection),
              static_cast<uint64_t>(kSeen) + kElectionWindow - kTimeWindow);

    gate.set_seen(kSeen + 20);
    const uint32_t election_floor = kSeen + kElectionWindow - kTimeWindow;
    EXPECT_EQ(
        gate.CheckSeal(FrameKind::kElection, Stamp{election_floor - 1, 3}),
        GateVerdict::kBelowFloor);
    EXPECT_EQ(
        gate.CheckOpen(FrameKind::kElection, Stamp{election_floor - 1, 3}, 1),
        GateVerdict::kBelowFloor);
    gate.set_seen(election_floor);
    EXPECT_EQ(gate.CheckSeal(FrameKind::kElection, Stamp{election_floor, 3}),
              GateVerdict::kAllowed);
}

// Rules S3.4 and S4. Section 13 test 5. Lean: safe_two_marks_seal_unique,
// risk_slot_two_frames_one_slot.
TEST(TimeGateSeal, OneSealPerStamp) {
    TimeGate gate = JoinedGate();
    // A node that joined long ago: no floor is in the way
    gate.set_floor(0);
    const Stamp stamp{kSeen, 7};
    ASSERT_EQ(gate.CheckSeal(FrameKind::kOrdinary, stamp),
              GateVerdict::kAllowed);
    gate.RecordSeal(stamp);
    EXPECT_EQ(gate.seal_mark(), stamp);

    // A second attempt in the slot, an earlier slot, an earlier superframe
    EXPECT_EQ(gate.CheckSeal(FrameKind::kOrdinary, stamp),
              GateVerdict::kMarkNotAbove);
    EXPECT_EQ(gate.CheckSeal(FrameKind::kOrdinary, Stamp{kSeen, 6}),
              GateVerdict::kMarkNotAbove);
    EXPECT_EQ(gate.CheckSeal(FrameKind::kElection, stamp),
              GateVerdict::kMarkNotAbove);
    EXPECT_EQ(gate.CheckSeal(FrameKind::kJoinRequest, stamp),
              GateVerdict::kMarkNotAbove);
    // The next slot and the next superframe are free
    EXPECT_EQ(gate.CheckSeal(FrameKind::kOrdinary, Stamp{kSeen, 8}),
              GateVerdict::kAllowed);
    EXPECT_EQ(gate.CheckSeal(FrameKind::kOrdinary, Stamp{kSeen + 1, 0}),
              GateVerdict::kAllowed);

    // The mark never goes back
    gate.RecordSeal(Stamp{kSeen, 2});
    EXPECT_EQ(gate.seal_mark(), stamp);
}

// Rules R2.5 and R2.6
TEST(TimeGateOpen, ChecksLockSyncWindowJoinAndFloor) {
    TimeGate gate = JoinedGate();
    const Stamp stamp{kSeen, 4};
    EXPECT_EQ(gate.CheckOpen(FrameKind::kOrdinary, stamp, 1),
              GateVerdict::kAllowed);

    gate.set_locked(true);
    EXPECT_EQ(gate.CheckOpen(FrameKind::kOrdinary, stamp, 1),
              GateVerdict::kLocked);
    gate.set_locked(false);

    gate.set_synced(false);
    EXPECT_EQ(gate.CheckOpen(FrameKind::kOrdinary, stamp, 1),
              GateVerdict::kNotSynced);
    gate.set_synced(true);

    EXPECT_EQ(gate.CheckOpen(FrameKind::kOrdinary, Stamp{kSeen + 2, 4}, 1),
              GateVerdict::kOutsideWindow);
    EXPECT_EQ(gate.CheckOpen(FrameKind::kElection, Stamp{kSeen + 2, 4}, 1),
              GateVerdict::kBelowFloor);

    gate.set_joined(false);
    EXPECT_EQ(gate.CheckOpen(FrameKind::kOrdinary, stamp, 1),
              GateVerdict::kNotJoined);
    // No frame kind is an exception on reception
    EXPECT_EQ(gate.CheckOpen(FrameKind::kJoinRequest, stamp, 1),
              GateVerdict::kNotJoined);
    gate.set_joined(true);

    gate.set_floor(kSeen + 1);
    EXPECT_EQ(gate.CheckOpen(FrameKind::kOrdinary, stamp, 1),
              GateVerdict::kBelowFloor);
}

// Rule R2.7 and R2.9. Section 13 tests 3 and 4. Lean:
// safe_replay_other_slot_refused, safe_two_marks_no_double_accept.
TEST(TimeGateOpen, MarkAndCacheStopReplays) {
    TimeGate gate = JoinedGate();
    const Stamp stamp{kSeen, 4};
    ASSERT_EQ(gate.CheckOpen(FrameKind::kOrdinary, stamp, 0xAAAA),
              GateVerdict::kAllowed);
    gate.RecordOpen(stamp, 0xAAAA);

    // The same frame again in its slot
    EXPECT_EQ(gate.CheckOpen(FrameKind::kOrdinary, stamp, 0xAAAA),
              GateVerdict::kDuplicate);
    // Another frame in the same slot (a subslotted slot)
    EXPECT_EQ(gate.CheckOpen(FrameKind::kOrdinary, stamp, 0xBBBB),
              GateVerdict::kAllowed);
    gate.RecordOpen(stamp, 0xBBBB);
    EXPECT_EQ(gate.CheckOpen(FrameKind::kOrdinary, stamp, 0xBBBB),
              GateVerdict::kDuplicate);

    // A later slot moves the mark, an earlier stamp is then refused
    const Stamp later{kSeen, 5};
    ASSERT_EQ(gate.CheckOpen(FrameKind::kOrdinary, later, 0xAAAA),
              GateVerdict::kAllowed);
    gate.RecordOpen(later, 0xAAAA);
    EXPECT_EQ(gate.recv_mark(), later);
    EXPECT_EQ(gate.CheckOpen(FrameKind::kOrdinary, stamp, 0xCCCC),
              GateVerdict::kMarkNotAbove);
}

// The two marks are independent. Section 13 test 6. Lean:
// safe_two_marks_accepts_frame_handled_after_seal,
// risk_one_mark_refuses_frame_handled_after_seal.
TEST(TimeGateOpen, FrameHandledAfterTheNodesOwnSealIsAccepted) {
    TimeGate gate = JoinedGate();
    const Stamp slot{kSeen, 9};
    // The node seals in its own subslot
    ASSERT_EQ(gate.CheckSeal(FrameKind::kOrdinary, slot),
              GateVerdict::kAllowed);
    gate.RecordSeal(slot);
    // A frame heard earlier in the same slot is handled afterwards
    EXPECT_EQ(gate.CheckOpen(FrameKind::kOrdinary, slot, 0x1234),
              GateVerdict::kAllowed);
    gate.RecordOpen(slot, 0x1234);
    // And reception does not block a later seal
    EXPECT_EQ(gate.CheckSeal(FrameKind::kOrdinary, Stamp{kSeen, 10}),
              GateVerdict::kAllowed);
}

// The cache holds a bounded number of tags per stamp
TEST(TimeGateOpen, FullCacheRefusesFurtherFramesOfTheStamp) {
    TimeGate gate = JoinedGate();
    const Stamp stamp{kSeen, 4};
    for (uint32_t tag = 1; tag <= TimeGate::kCacheCapacity; ++tag) {
        ASSERT_EQ(gate.CheckOpen(FrameKind::kOrdinary, stamp, tag),
                  GateVerdict::kAllowed);
        gate.RecordOpen(stamp, tag);
    }
    EXPECT_EQ(gate.CheckOpen(FrameKind::kOrdinary, stamp, 0xFFFF),
              GateVerdict::kDuplicate);
    EXPECT_EQ(gate.CheckOpen(FrameKind::kOrdinary, Stamp{kSeen, 5}, 0xFFFF),
              GateVerdict::kAllowed);
}

// Rule R4. Lean: safe_slot_unique_checked.
TEST(TimeGateResume, RestoredMarkIsStrict) {
    TimeGate gate = JoinedGate();
    gate.set_locked(true);
    const Stamp seal_mark{kSeen, 7};
    const Stamp recv_mark{kSeen, 4};
    gate.RestoreMarks(seal_mark, recv_mark);
    EXPECT_FALSE(gate.locked());
    EXPECT_FALSE(gate.synced());
    EXPECT_EQ(gate.checks_this_slot(), 0);
    gate.set_synced(true);

    // Nothing at the restored receive stamp, whatever its tag
    EXPECT_EQ(gate.CheckOpen(FrameKind::kOrdinary, recv_mark, 0x77),
              GateVerdict::kDuplicate);
    EXPECT_EQ(gate.CheckOpen(FrameKind::kOrdinary, Stamp{kSeen, 3}, 0x77),
              GateVerdict::kMarkNotAbove);
    EXPECT_EQ(gate.CheckOpen(FrameKind::kOrdinary, Stamp{kSeen, 5}, 0x77),
              GateVerdict::kAllowed);
    // The seal mark is strict as always
    EXPECT_EQ(gate.CheckSeal(FrameKind::kOrdinary, seal_mark),
              GateVerdict::kMarkNotAbove);
    EXPECT_EQ(gate.CheckSeal(FrameKind::kOrdinary, Stamp{kSeen, 8}),
              GateVerdict::kAllowed);

    // A new stamp opens a fresh cache
    gate.RecordOpen(Stamp{kSeen, 5}, 0x77);
    EXPECT_EQ(gate.CheckOpen(FrameKind::kOrdinary, Stamp{kSeen, 5}, 0x78),
              GateVerdict::kAllowed);
}

// Rule F5 and rule R2.3
TEST(TimeGateCap, CountsChecksPerSlot) {
    TimeGate gate;
    const uint8_t cap = 6;  // 5 subslots and one more
    for (uint8_t i = 0; i < cap; ++i) {
        EXPECT_TRUE(gate.HasCheckLeft(cap));
        gate.CountCheck();
    }
    EXPECT_FALSE(gate.HasCheckLeft(cap));
    gate.StartSlot();
    EXPECT_TRUE(gate.HasCheckLeft(cap));
    EXPECT_EQ(gate.checks_this_slot(), 0);
}

TEST(TimeGateFlags, ExportsItsBits) {
    TimeGate gate;
    EXPECT_EQ(gate.ExportFlags(), TimeGate::kFlagMarkValid);
    gate.set_joined(true);
    gate.set_synced(true);
    gate.set_locked(true);
    gate.set_tentative(true);
    EXPECT_EQ(gate.ExportFlags(),
              TimeGate::kFlagMarkValid | TimeGate::kFlagJoined |
                  TimeGate::kFlagSynced | TimeGate::kFlagLocked |
                  TimeGate::kFlagTentative);
}

}  // namespace
}  // namespace security
}  // namespace loramesher

#endif  // LORAMESHER_ENABLE_AUTHENTICATED_MODE
