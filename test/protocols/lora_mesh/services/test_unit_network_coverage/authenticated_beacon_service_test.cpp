/**
 * @file authenticated_beacon_service_test.cpp
 * @brief What the network service does with a sync beacon in authenticated
 * mode: which beacons a member handles and what each verdict changes
 */

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "os/os_port.hpp"
#include "protocols/lora_mesh/services/message_queue_service.hpp"
#include "protocols/lora_mesh/services/network_service.hpp"
#include "protocols/lora_mesh/services/superframe_service.hpp"
#include "security/build_options.hpp"
#include "security/memory_security_store.hpp"
#include "security/security_engine.hpp"
#include "types/messages/loramesher/join_request_message.hpp"
#include "types/messages/loramesher/join_response_message.hpp"
#include "types/messages/loramesher/sync_beacon_message.hpp"
#include "types/messages/wire_version.hpp"

#ifdef ARDUINO

TEST(AuthenticatedBeaconServiceTest, SkipOnArduino) {
    GTEST_SKIP();
}

#else

#include "os/rtos_mock.hpp"

#if LORAMESHER_ENABLE_AUTHENTICATED_MODE

namespace loramesher {
namespace protocols {
namespace lora_mesh {
namespace test {

using ProtocolState = INetworkService::ProtocolState;
using SlotType = types::protocols::lora_mesh::SlotAllocation::SlotType;

/**
 * A member in NORMAL_OPERATION with an engine that is joined and follows the
 * manager.
 *
 * The service receives beacons as the protocol hands them over, after the
 * tag check. To get a joined engine without a second node, the engine is
 * built for the manager's address and starts a term: it then holds the state
 * of a joined node whose owner is the manager. The service runs as a
 * member, so nothing advances the engine's time but the beacons it follows.
 */
class AuthenticatedBeaconServiceTest : public ::testing::Test {
   protected:
    static constexpr AddressType kManager = 0x1000;
    static constexpr AddressType kOtherManager = 0x3000;
    static constexpr AddressType kRelay = 0x2002;
    static constexpr AddressType kMember = 0x2001;
    static constexpr uint16_t kNetworkId = 0xBEEF;
    static constexpr uint8_t kTotalSlots = 20;
    static constexpr uint16_t kSlotMs = 1000;
    static constexpr uint32_t kSuperframeMs = kTotalSlots * kSlotMs;
    /// A reception that ends this long after the superframe start began in
    /// the first sync slot
    static constexpr uint32_t kInBandMs = 370;
    /// And this long after it, in the middle of the superframe
    static constexpr uint32_t kOutOfBandMs = 12000;
    static constexpr security::Key128 kKey = {
        0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
        0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F};

    void SetUp() override {
        mock_ = dynamic_cast<os::RTOSMock*>(&GetRTOS());
        ASSERT_NE(mock_, nullptr);
        mock_->SeedRandom(42);
        mock_->setTimeMode(os::RTOSMock::TimeMode::kVirtualTime);

        message_queue_ = std::make_shared<MessageQueueService>(10);
        superframe_ = std::make_shared<SuperframeService>();
        service_ = std::make_unique<NetworkService>(kMember, message_queue_,
                                                    superframe_, nullptr);
        config_.node_address = kMember;
        config_.node_role = NodeRole::NODE_ONLY;
        config_.max_hops = 5;
        config_.max_packet_size = 255;
        config_.slots.default_data_slots = 2;
        config_.slots.max_network_nodes = 20;
        config_.frame_overhead = security::kTagSize;
        ASSERT_TRUE(service_->Configure(config_));

        engine_ = std::make_shared<security::SecurityEngine>(
            kManager, std::make_shared<security::MemorySecurityStore>());
        ASSERT_TRUE(engine_->Init(kKey));
        service_->SetSecurityEngine(engine_);

        JoinNetwork();
    }

    void TearDown() override {
        service_.reset();
        superframe_.reset();
        message_queue_.reset();
        mock_->setTimeMode(os::RTOSMock::TimeMode::kRealTime);
    }

    /// A beacon as the protocol hands it to the service
    BaseMessage Beacon(uint32_t net_time, AddressType manager = kManager,
                       uint8_t hop_count = 0, uint8_t layout_flags = 0) {
        auto beacon = SyncBeaconMessage::CreateOriginal(
            0xFFFF, manager, kNetworkId, kTotalSlots, kSlotMs, manager, 0, 4,
            3);
        EXPECT_TRUE(beacon.has_value());
        // A forwarded copy keeps the node count of the manager's beacon
        for (uint8_t hop = 0; hop < hop_count; ++hop) {
            beacon = beacon->CreateForwardedBeacon(kRelay, 0, 0);
            EXPECT_TRUE(beacon.has_value());
        }
        beacon->SetVersioned(
            wire::MakeVerFlags(wire::kWireVersion, layout_flags),
            config_.slots.Sanitized().ConfigHash());
        beacon->SetNetTime(net_time);
        return beacon->ToBaseMessage();
    }

    /// How much later beacons may put the schedule, before any drift:
    /// the guard time of the fixture, 50 ms
    uint32_t Allowance() const {
        return security::TimingAllowanceMs(config_.guard_time_ms);
    }

    /// Largest honest clock error of the engine, in whole milliseconds
    uint32_t DriftMs() const {
        return security::DriftCeilMs(engine_->timing().drift_us);
    }

    /// Moves to @p offset_ms after the start of the next superframe of the
    /// node's schedule, or before it when negative, and handles no
    /// superframe start
    void MoveToNextSuperframe(int32_t offset_ms) {
        const uint32_t target = SuperframeStart() + kSuperframeMs +
                                static_cast<uint32_t>(offset_ms);
        mock_->advanceTime(target - mock_->getTickCount());
    }

    bool Receive(const BaseMessage& message) {
        return service_->ProcessReceivedMessage(message,
                                                GetRTOS().getTickCount());
    }

    void JoinNetwork() {
        ASSERT_TRUE(superframe_->StartSuperframe());
        ASSERT_TRUE(service_->StartDiscovery(5000));
        ASSERT_TRUE(Receive(Beacon(security::MakeNetTime(1, 7))));
        ASSERT_EQ(service_->GetState(), ProtocolState::JOINING);

        auto response = JoinResponseMessage::Create(
            kMember, kManager, kNetworkId, 2,
            JoinResponseHeader::ResponseStatus::ACCEPTED, {}, kMember, 0, 2);
        ASSERT_TRUE(response.has_value());
        ASSERT_TRUE(Receive(response->ToBaseMessage()));
        ASSERT_EQ(service_->GetState(), ProtocolState::NORMAL_OPERATION);
        ASSERT_EQ(service_->GetNetworkManagerAddress(), kManager);

        // The engine becomes a joined node that follows the manager
        ASSERT_TRUE(engine_->StartTerm(kNetworkId,
                                       service_->GetSecuritySchedule(),
                                       GetRTOS().getTickCount()));
        base_time_ = engine_->SeenNetTime();
        index_ = 0;
    }

    uint32_t SuperframeStart() { return superframe_->GetSlotStartTime(0); }

    /// Moves to the start of the next superframe of the node's schedule
    void NextSuperframe() {
        const uint32_t next_start = SuperframeStart() + kSuperframeMs;
        mock_->advanceTime(next_start - mock_->getTickCount());
        ASSERT_TRUE(superframe_->HandleNewSuperframe());
        ASSERT_TRUE(service_->HandleSuperframeStart());
        ++index_;
    }

    /// Network time of the superframe the node is in
    uint32_t TimeNow() const { return base_time_ + index_; }

    /// A superframe in which the node follows the manager's beacon
    void NextSuperframeWithBeacon(uint8_t hop_count = 0) {
        NextSuperframe();
        mock_->advanceTime(kInBandMs);
        ASSERT_TRUE(Receive(Beacon(TimeNow(), kManager, hop_count)));
        ASSERT_TRUE(service_->ReceivedSyncBeaconWithin(0));
        ASSERT_EQ(engine_->SeenNetTime(), TimeNow());
    }

    os::RTOSMock* mock_ = nullptr;
    INetworkService::NetworkConfig config_;
    std::shared_ptr<MessageQueueService> message_queue_;
    std::shared_ptr<SuperframeService> superframe_;
    std::unique_ptr<NetworkService> service_;
    std::shared_ptr<security::SecurityEngine> engine_;
    uint32_t base_time_ = 0;
    uint32_t index_ = 0;
};

/**
 * Rule B3. A member that heard the beacon of the superframe handles no
 * beacon outside its sync slots: a beacon sent again in the middle of the
 * superframe moves neither its time nor its timing. A member that missed
 * the beacon listens for one wherever it comes.
 */
TEST_F(AuthenticatedBeaconServiceTest,
       MemberInStepIgnoresABeaconOutsideItsSyncSlots) {
    NextSuperframeWithBeacon();
    const uint32_t start = SuperframeStart();

    // A beacon that rule B2 alone would follow, in the middle of the
    // superframe
    mock_->advanceTime(kOutOfBandMs - kInBandMs);
    ASSERT_TRUE(Receive(Beacon(TimeNow() + 1)));
    EXPECT_FALSE(service_->ReceivedSyncBeaconWithin(0));
    EXPECT_EQ(engine_->SeenNetTime(), TimeNow());
    EXPECT_EQ(SuperframeStart(), start);

    // The next superframe brings no beacon in the sync slots, so the
    // member listens everywhere. A beacon with the timing of the network
    // that comes later in it is followed: here one that a relay sends in
    // its own sync slot, with the delay it took written in it.
    NextSuperframe();
    mock_->advanceTime(kInBandMs + kSlotMs);
    EXPECT_FALSE(service_->HeardSyncBeaconThisSuperframe());
    auto relayed = SyncBeaconMessage::CreateForwarded(
        0xFFFF, kRelay, kNetworkId, kTotalSlots, kSlotMs, kManager, 1, kSlotMs,
        0, 4);
    ASSERT_TRUE(relayed.has_value());
    relayed->SetVersioned(wire::MakeVerFlags(wire::kWireVersion, 0),
                          config_.slots.Sanitized().ConfigHash());
    relayed->SetNetTime(TimeNow());
    ASSERT_TRUE(Receive(relayed->ToBaseMessage()));
    EXPECT_TRUE(service_->ReceivedSyncBeaconWithin(0));
    EXPECT_EQ(engine_->SeenNetTime(), TimeNow());
}

/**
 * Rule B7, the trace "one lost beacon, then a late copy". The true beacon
 * of a superframe is lost and its recorded copy comes 12 s later, with a
 * valid tag and a network time the member has not seen. The copy would put
 * the superframe 12 s late: it is refused, the schedule stays, and the true
 * beacon of the next superframe is followed.
 * Lean: defect_a2_one_lost_beacon_holds_member_late (the trace),
 * safe_budget_lag_bounded (the rule).
 */
TEST_F(AuthenticatedBeaconServiceTest, LostBeaconThenLateCopyIsRefused) {
    NextSuperframeWithBeacon();
    const uint32_t late = engine_->GetStats().beacon_late;

    NextSuperframe();
    const uint32_t start = SuperframeStart();
    const uint32_t seen = engine_->SeenNetTime();
    mock_->advanceTime(kOutOfBandMs);
    ASSERT_FALSE(service_->HeardSyncBeaconThisSuperframe());
    ASSERT_TRUE(Receive(Beacon(TimeNow())));
    EXPECT_EQ(engine_->GetStats().beacon_late, late + 1);
    EXPECT_EQ(engine_->SeenNetTime(), seen);
    EXPECT_EQ(SuperframeStart(), start);
    EXPECT_FALSE(service_->ReceivedSyncBeaconWithin(0));
    EXPECT_EQ(service_->GetState(), ProtocolState::NORMAL_OPERATION);

    // The network goes on and the member is still in step with it
    NextSuperframeWithBeacon();
    EXPECT_EQ(SuperframeStart(), start + kSuperframeMs);
    EXPECT_EQ(engine_->GetStats().beacon_late, late + 1);
}

/**
 * Rule B7, the trace "beacons lost in a row, each copy a little later".
 * Every true beacon is lost and its copy comes 15 ms later than the one
 * before. Each copy alone is a small step. The sum of the steps is what
 * the member limits: it stops at the guard time, the next copies are
 * refused, and after two refused in a row the member asks for a new timing
 * proof with a join. It claims no network meanwhile.
 * Lean: risk_bound_above_tolerance_accumulates and
 * risk_symmetric_bound_refuses_the_truth (the traces),
 * safe_budget_lag_bounded (the rule).
 */
TEST_F(AuthenticatedBeaconServiceTest, CopiesEachALittleLaterStopAtTheBudget) {
    constexpr uint32_t kStepMs = 15;
    NextSuperframeWithBeacon();
    const uint32_t true_start = SuperframeStart();
    const uint32_t late = engine_->GetStats().beacon_late;

    uint32_t followed = 0;
    uint32_t round = 0;
    while (service_->GetState() == ProtocolState::NORMAL_OPERATION &&
           round < 12) {
        ++round;
        SCOPED_TRACE(round);
        NextSuperframe();
        // The copy of this round lies one step after the copy of the round
        // before, wherever the member's schedule is by now
        const uint32_t place =
            true_start + round * (kSuperframeMs + kStepMs) + kInBandMs;
        mock_->advanceTime(place - mock_->getTickCount());
        ASSERT_TRUE(Receive(Beacon(TimeNow())));
        if (engine_->SeenNetTime() == TimeNow() &&
            service_->GetState() == ProtocolState::NORMAL_OPERATION) {
            ++followed;
        }
        if (service_->GetState() != ProtocolState::NORMAL_OPERATION) {
            // A node that joins again takes the timing of what it hears
            // until its join answer proves the schedule
            break;
        }
        // The schedule of a member never passes the bound against the
        // network
        const uint32_t lag =
            SuperframeStart() - (true_start + round * kSuperframeMs);
        EXPECT_LE(lag, Allowance() + 2 * DriftMs());
        EXPECT_LE(engine_->timing().shift_ms,
                  static_cast<int64_t>(Allowance() + DriftMs()));
    }
    // The guard time of 50 ms holds the first two copies. The two after
    // them are refused, and the second of those starts the join.
    EXPECT_EQ(followed, 2u);
    EXPECT_EQ(round, 4u);
    EXPECT_EQ(engine_->GetStats().beacon_late, late + 2);
    EXPECT_EQ(engine_->GetStats().late_beacon_rejoins, 1u);
    EXPECT_EQ(service_->GetState(), ProtocolState::JOINING);
    EXPECT_FALSE(engine_->gate().joined());
    EXPECT_FALSE(message_queue_->HasMessage(MessageType::NM_CLAIM));
}

/**
 * Rule B7. A true beacon that the budget of the member does not hold, as
 * after a join request that reached the sponsor late, is refused once and
 * the member goes on. When the next one is refused as well the manager is
 * plainly there, so the member does not wait for an election: it joins
 * again, which proves its timing anew.
 */
TEST_F(AuthenticatedBeaconServiceTest, TwoLateBeaconsInARowStartAJoin) {
    NextSuperframeWithBeacon();
    std::vector<std::pair<security::SecurityEvent, uint32_t>> events;
    engine_->SetEventCallback(
        [&events](security::SecurityEvent event, uint32_t value) {
            events.emplace_back(event, value);
        });

    // One late beacon, then one in place: nothing happens
    NextSuperframe();
    mock_->advanceTime(kInBandMs + 200);
    ASSERT_TRUE(Receive(Beacon(TimeNow())));
    EXPECT_EQ(engine_->GetStats().beacon_late, 1u);
    EXPECT_EQ(service_->GetState(), ProtocolState::NORMAL_OPERATION);
    NextSuperframeWithBeacon();
    EXPECT_TRUE(events.empty());

    // Two late beacons in a row
    NextSuperframe();
    mock_->advanceTime(kInBandMs + 200);
    ASSERT_TRUE(Receive(Beacon(TimeNow())));
    EXPECT_EQ(service_->GetState(), ProtocolState::NORMAL_OPERATION);
    EXPECT_TRUE(engine_->gate().joined());
    NextSuperframe();
    mock_->advanceTime(kInBandMs + 200);
    ASSERT_TRUE(Receive(Beacon(TimeNow())));
    EXPECT_EQ(service_->GetState(), ProtocolState::JOINING);
    EXPECT_FALSE(engine_->gate().joined());
    EXPECT_TRUE(engine_->gate().tentative());
    EXPECT_EQ(engine_->GetStats().beacon_late, 3u);
    EXPECT_EQ(engine_->GetStats().late_beacon_rejoins, 1u);
    ASSERT_EQ(events.size(), 1u);
    EXPECT_EQ(events[0].first, security::SecurityEvent::kBeaconsTooLate);
    EXPECT_FALSE(message_queue_->HasMessage(MessageType::NM_CLAIM));
    EXPECT_EQ(service_->GetNetworkManagerAddress(), kManager);
}

/**
 * Rule B7, "earlier is truer". A member that copies made late hears the
 * true beacon before its own superframe starts. The beacon puts the
 * superframe earlier than the member's clock, which no recorded copy can
 * do, so it is followed at once, also by a member that heard a beacon in
 * the superframe before, and the lateness is gone.
 * Lean: fixed_earlier_beacon_resets, fixed_earlier_beacon_ends_the_creep,
 * safe_budget_true_beacon_followed.
 */
TEST_F(AuthenticatedBeaconServiceTest, EarlierTrueBeaconPutsTheMemberRight) {
    constexpr uint32_t kStepMs = 40;
    NextSuperframeWithBeacon();
    const uint32_t true_start = SuperframeStart();
    NextSuperframe();
    mock_->advanceTime(kInBandMs + kStepMs);
    ASSERT_TRUE(Receive(Beacon(TimeNow())));
    ASSERT_EQ(engine_->SeenNetTime(), TimeNow());
    const int64_t shift = engine_->timing().shift_ms;
    ASSERT_GE(shift, static_cast<int64_t>(kStepMs));
    ASSERT_TRUE(service_->HeardSyncBeaconThisSuperframe());

    // The true beacon of superframe 2 arrives before the member's own
    // superframe 2 starts
    MoveToNextSuperframe(static_cast<int32_t>(kInBandMs) -
                         static_cast<int32_t>(shift));
    ASSERT_LT(mock_->getTickCount(), SuperframeStart() + kSuperframeMs);
    ASSERT_TRUE(Receive(Beacon(TimeNow() + 1)));
    ++index_;
    EXPECT_EQ(engine_->SeenNetTime(), TimeNow());
    EXPECT_LE(engine_->timing().shift_ms, 20);
    EXPECT_LE(SuperframeStart() - (true_start + 2 * kSuperframeMs), 20u);
    EXPECT_EQ(engine_->GetStats().beacon_late, 0u);
}

/**
 * Rule B7. The network time decides whether a beacon is new, not its
 * place. A member that missed beacons is fed the beacon it followed last,
 * 12 s into a later superframe: it gives no timing however many beacons
 * the member missed, so a node cannot be held at one time and made later
 * with every wake.
 * Lean: defect_a2_deep_sleeper_frozen (the trace).
 */
TEST_F(AuthenticatedBeaconServiceTest,
       BeaconOfTheTimeAlreadyFollowedGivesNoTimingAfterMissedBeacons) {
    NextSuperframeWithBeacon();
    const uint32_t followed = TimeNow();
    const uint32_t true_start = SuperframeStart();
    for (uint32_t round = 1; round <= 3; ++round) {
        SCOPED_TRACE(round);
        NextSuperframe();
        mock_->advanceTime(kOutOfBandMs);
        ASSERT_FALSE(service_->HeardSyncBeaconThisSuperframe());
        ASSERT_TRUE(Receive(Beacon(followed)));
        ASSERT_TRUE(Receive(Beacon(followed, kManager, 1)));
        EXPECT_EQ(engine_->SeenNetTime(), followed);
        EXPECT_EQ(SuperframeStart(), true_start + round * kSuperframeMs);
        EXPECT_FALSE(service_->ReceivedSyncBeaconWithin(0));
    }
}

/**
 * Rule B7. The budget grows only with the error an honest clock can have.
 * When twice that error passes one slot the member no longer follows: it
 * joins again under a new challenge, which is the only thing that renews
 * the budget, and reports it.
 */
TEST_F(AuthenticatedBeaconServiceTest, UsedUpBudgetLeadsToAJoinAndAnEvent) {
    // 1000 ppm of 20 s is 20 ms a superframe: the budget of a 1 s slot
    // lasts 25 superframes
    service_->SetAwakeClockTolerancePpm(1000);
    std::vector<std::pair<security::SecurityEvent, uint32_t>> events;
    engine_->SetEventCallback(
        [&events](security::SecurityEvent event, uint32_t value) {
            events.emplace_back(event, value);
        });

    // The node's clock runs at the edge of the tolerance: every beacon
    // comes 20 ms later than the node expects it, and none is refused.
    // From three quarters of the budget on the node asks for a renewal
    // with a join request and stays in normal operation. Nobody answers
    // here.
    uint32_t superframes = 0;
    uint32_t first_request = 0;
    while (service_->GetState() == ProtocolState::NORMAL_OPERATION &&
           superframes < 100) {
        NextSuperframe();
        mock_->advanceTime(kInBandMs + 10);
        ASSERT_TRUE(Receive(Beacon(TimeNow())));
        ++superframes;
        if (first_request == 0 &&
            message_queue_->HasMessage(MessageType::JOIN_REQUEST)) {
            first_request = superframes;
        }
        if (service_->GetState() == ProtocolState::NORMAL_OPERATION) {
            EXPECT_EQ(engine_->SeenNetTime(), TimeNow());
            EXPECT_LE(
                security::LatenessBoundMs(engine_->timing(),
                                          config_.guard_time_ms),
                security::TimingBudgetMaxMs(kSlotMs, config_.guard_time_ms));
        }
    }
    EXPECT_EQ(superframes, security::SuperframesPerRenewal(1000, kTotalSlots));
    EXPECT_EQ(first_request,
              3 * security::SuperframesPerRenewal(1000, kTotalSlots) / 4 + 1);
    EXPECT_EQ(service_->GetState(), ProtocolState::JOINING);
    EXPECT_FALSE(engine_->gate().joined());
    EXPECT_TRUE(engine_->gate().tentative());
    EXPECT_EQ(engine_->GetStats().beacon_late, 0u);
    EXPECT_EQ(engine_->GetStats().timing_rejoins, 1u);
    EXPECT_EQ(engine_->GetStats().timing_renewals, 0u);
    ASSERT_EQ(events.size(), 1u);
    EXPECT_EQ(events[0].first, security::SecurityEvent::kTimingBudgetRenewal);
    EXPECT_LE(events[0].second,
              security::TimingBudgetMaxMs(kSlotMs, config_.guard_time_ms));
}

/**
 * A budget that lasts 250 superframes has room for turns. The member sends
 * the first request of its renewal in the first superframe after half of
 * the budget whose network time is its turn, and does not wait for three
 * quarters. Lean: not modelled.
 */
TEST_F(AuthenticatedBeaconServiceTest, FirstRenewalRequestWaitsForTheTurn) {
    // 100 ppm of 20 s is 2 ms a superframe: the budget of a 1 s slot lasts
    // 250 superframes
    service_->SetAwakeClockTolerancePpm(100);
    const uint32_t budget = security::SuperframesPerRenewal(100, kTotalSlots);
    ASSERT_EQ(budget, 250u);

    uint32_t first_request = 0;
    uint32_t request_time = 0;
    for (uint32_t superframe = 1;
         superframe <= 3 * budget / 4 && first_request == 0; ++superframe) {
        NextSuperframe();
        mock_->advanceTime(kInBandMs);
        ASSERT_TRUE(Receive(Beacon(TimeNow())));
        ASSERT_EQ(service_->GetState(), ProtocolState::NORMAL_OPERATION);
        if (message_queue_->HasMessage(MessageType::JOIN_REQUEST)) {
            first_request = superframe;
            request_time = TimeNow();
        }
    }
    EXPECT_GT(first_request, budget / 2);
    EXPECT_LE(first_request, budget / 2 + security::kRenewalTurns);
    EXPECT_TRUE(security::IsRenewalTurn(request_time,
                                        service_->GetMyControlSlotIndex()));
}

/**
 * A member whose renewal request gets no answer repeats it in its own turn
 * until three quarters of the budget are used, so 16 superframes after the
 * request before, and never in the turn of another member. From three
 * quarters on it repeats after the wait it draws, and has at least three
 * more requests before the budget ends. Lean: not modelled.
 */
TEST_F(AuthenticatedBeaconServiceTest, RepeatedRenewalRequestWaitsForTheTurn) {
    service_->SetAwakeClockTolerancePpm(100);
    const uint32_t budget = security::SuperframesPerRenewal(100, kTotalSlots);
    ASSERT_EQ(budget, 250u);
    const uint32_t three_quarters = 3 * budget / 4;

    std::vector<uint32_t> in_turns;
    std::vector<uint32_t> after;
    uint32_t asked = engine_->GetStats().timing_renewals_asked;
    for (uint32_t superframe = 1; superframe + 2 < budget; ++superframe) {
        NextSuperframe();
        mock_->advanceTime(kInBandMs);
        ASSERT_TRUE(Receive(Beacon(TimeNow())));
        ASSERT_EQ(service_->GetState(), ProtocolState::NORMAL_OPERATION);
        const uint32_t now_asked = engine_->GetStats().timing_renewals_asked;
        if (now_asked == asked) {
            continue;
        }
        ASSERT_EQ(now_asked, asked + 1);
        asked = now_asked;
        if (superframe <= three_quarters) {
            EXPECT_TRUE(security::IsRenewalTurn(
                TimeNow(), service_->GetMyControlSlotIndex()))
                << superframe;
            in_turns.push_back(superframe);
        } else {
            after.push_back(superframe);
        }
    }
    ASSERT_GE(in_turns.size(), 3u);
    EXPECT_GT(in_turns[0], budget / 2);
    for (size_t i = 1; i < in_turns.size(); ++i) {
        EXPECT_EQ(in_turns[i] - in_turns[i - 1], security::kRenewalTurns) << i;
    }
    ASSERT_GE(after.size(), 3u);
    for (size_t i = 1; i < after.size(); ++i) {
        const uint32_t gap = after[i] - after[i - 1];
        EXPECT_GE(gap, TimingRenewalSchedule::kRetrySuperframes) << i;
        EXPECT_LT(gap, TimingRenewalSchedule::kRetrySuperframes +
                           TimingRenewalSchedule::kRetrySpreadSuperframes)
            << i;
    }
}

/**
 * The answer to a timing renewal is timed on the node's tick counter from
 * the request on, and a deep sleep ends that count. So a member holds its
 * sleeps for two superframes after each renewal request, and sleeps again
 * until it sends the next one. The next one follows after four superframes
 * and the wait of its own that the member draws.
 */
TEST_F(AuthenticatedBeaconServiceTest, MemberHoldsItsSleepsForARenewalAnswer) {
    // A budget whose last quarter holds the longest wait of a repetition
    service_->SetAwakeClockTolerancePpm(500);
    const uint32_t first_request =
        3 * security::SuperframesPerRenewal(500, kTotalSlots) / 4 + 1;

    const uint32_t gap = TimingRenewalSchedule::kRetrySuperframes +
                         TimingRenewalSchedule::RetrySpread(kMember, 0);

    std::vector<bool> held;
    for (uint32_t superframe = 1; superframe <= first_request + gap + 1;
         ++superframe) {
        NextSuperframe();
        mock_->advanceTime(kInBandMs + 10);
        ASSERT_TRUE(Receive(Beacon(TimeNow())));
        ASSERT_EQ(service_->GetState(), ProtocolState::NORMAL_OPERATION);
        const char* hold = service_->GetSleepHold();
        if (superframe + 1 >= first_request && hold) {
            EXPECT_STREQ(hold, "renewing the timing proof") << superframe;
        }
        held.push_back(hold != nullptr &&
                       std::string(hold) == "renewing the timing proof");
        EXPECT_EQ(message_queue_->HasMessage(MessageType::JOIN_REQUEST),
                  superframe >= first_request)
            << superframe;
    }
    // Free to sleep until the request, awake for two superframes after it,
    // free until the request that follows, and awake again from there
    std::vector<bool> expected_tail = {false, true, true};
    expected_tail.resize(1 + gap, false);
    expected_tail.push_back(true);
    expected_tail.push_back(true);
    ASSERT_GE(held.size(), expected_tail.size());
    EXPECT_EQ(std::vector<bool>(held.end() - expected_tail.size(), held.end()),
              expected_tail);
    for (size_t i = 0; i + expected_tail.size() < held.size(); ++i) {
        EXPECT_FALSE(held[i]) << i;
    }
}

/**
 * Rule B3. A beacon of the network time the member follows already, heard
 * a superframe later, gives no timing and does not count as a beacon
 * received, also when it travelled fewer hops than the one the member used:
 * the member's clock has moved on, and it does not go back.
 */
TEST_F(AuthenticatedBeaconServiceTest,
       BeaconOfTheTimeAlreadyFollowedGivesNoTiming) {
    NextSuperframeWithBeacon(2);
    const uint32_t followed = TimeNow();

    // The same beacon again in the sync slots of the next superframe
    NextSuperframe();
    mock_->advanceTime(kInBandMs);
    const uint32_t start = SuperframeStart();
    ASSERT_TRUE(Receive(Beacon(followed, kManager, 2)));
    EXPECT_FALSE(service_->ReceivedSyncBeaconWithin(0));
    EXPECT_EQ(SuperframeStart(), start);
    ASSERT_TRUE(Receive(Beacon(followed, kManager, 3)));
    EXPECT_FALSE(service_->ReceivedSyncBeaconWithin(0));
    EXPECT_EQ(SuperframeStart(), start);
    EXPECT_EQ(service_->GetState(), ProtocolState::NORMAL_OPERATION);

    // A copy that travelled fewer hops and comes a superframe late is not
    // handled either: the node's clock has moved on
    ASSERT_TRUE(Receive(Beacon(followed, kManager, 1)));
    EXPECT_FALSE(service_->ReceivedSyncBeaconWithin(0));
    EXPECT_EQ(SuperframeStart(), start);
}

/**
 * Rule B2 at the service. A beacon that the engine refuses changes nothing:
 * it is not counted as received, gives no timing and is not forwarded.
 */
TEST_F(AuthenticatedBeaconServiceTest, RefusedBeaconChangesNothing) {
    NextSuperframeWithBeacon();
    NextSuperframeWithBeacon();
    // One superframe without a beacon, so the member listens everywhere
    NextSuperframe();
    NextSuperframe();
    mock_->advanceTime(kInBandMs);
    const uint32_t start = SuperframeStart();
    const uint32_t seen = engine_->SeenNetTime();
    const uint32_t refused = engine_->GetStats().beacon_refused;
    const size_t queued =
        message_queue_->GetQueueSize(SlotType::SYNC_BEACON_TX);

    // A beacon with a lower time than the last one followed
    ASSERT_TRUE(Receive(Beacon(seen - 1)));
    EXPECT_EQ(engine_->GetStats().beacon_refused, refused + 1);
    EXPECT_FALSE(service_->ReceivedSyncBeaconWithin(0));
    EXPECT_EQ(SuperframeStart(), start);
    EXPECT_EQ(engine_->SeenNetTime(), seen);
    EXPECT_EQ(message_queue_->GetQueueSize(SlotType::SYNC_BEACON_TX), queued);
    EXPECT_EQ(service_->GetState(), ProtocolState::NORMAL_OPERATION);

    // A beacon of the time the node's clock expects from a node that is
    // not the manager it follows
    ASSERT_TRUE(Receive(Beacon(TimeNow(), kOtherManager)));
    EXPECT_EQ(engine_->GetStats().beacon_refused, refused + 2);
    EXPECT_FALSE(service_->ReceivedSyncBeaconWithin(0));
    EXPECT_EQ(SuperframeStart(), start);
    EXPECT_EQ(service_->GetNetworkManagerAddress(), kManager);
}

/**
 * Rule B2 at the service. The first beacon of another manager with a later
 * time is held: the member keeps its manager, its time and its timing, and
 * the beacon does not count as received.
 */
TEST_F(AuthenticatedBeaconServiceTest, HeldBeaconChangesNothing) {
    NextSuperframeWithBeacon();
    NextSuperframe();
    NextSuperframe();
    mock_->advanceTime(kInBandMs);
    const uint32_t start = SuperframeStart();
    const uint32_t seen = engine_->SeenNetTime();
    const uint32_t held = engine_->GetStats().beacon_held;

    ASSERT_TRUE(Receive(Beacon(TimeNow() + 4096, kOtherManager)));
    EXPECT_EQ(engine_->GetStats().beacon_held, held + 1);
    EXPECT_FALSE(service_->ReceivedSyncBeaconWithin(0));
    EXPECT_EQ(SuperframeStart(), start);
    EXPECT_EQ(engine_->SeenNetTime(), seen);
    EXPECT_EQ(service_->GetNetworkManagerAddress(), kManager);
    EXPECT_EQ(service_->GetState(), ProtocolState::NORMAL_OPERATION);
}

/**
 * The missed beacon count with the windows of the mode. A member enters
 * FAULT_RECOVERY at the start of the sixth superframe after the last beacon
 * it followed: five superframes ended without one. Its clock is then 6
 * past that beacon, inside the election window of 16.
 */
TEST_F(AuthenticatedBeaconServiceTest,
       FaultRecoveryStartsInsideTheElectionWindow) {
    NextSuperframeWithBeacon();
    const uint32_t seen = engine_->SeenNetTime();

    uint32_t superframes = 0;
    while (service_->GetState() == ProtocolState::NORMAL_OPERATION &&
           superframes < 2 * security::kElectionWindow) {
        NextSuperframe();
        ++superframes;
    }
    ASSERT_EQ(service_->GetState(), ProtocolState::FAULT_RECOVERY);
    EXPECT_EQ(superframes, kMaxNoReceivedSyncBeacons + 1u);
    EXPECT_EQ(engine_->ClockAt(GetRTOS().getTickCount()) - seen,
              kMaxNoReceivedSyncBeacons + 1u);
    EXPECT_LT(kMaxNoReceivedSyncBeacons + 1u, security::kElectionWindow);
    EXPECT_EQ(engine_->SeenNetTime(), seen);
}

/**
 * Rule B2 for a node in FAULT_RECOVERY. A beacon heard there starts a new
 * join, but only a beacon the engine follows: a beacon that was recorded
 * before the node lost its manager leaves it where it is, a member of its
 * network that waits for the election.
 */
TEST_F(AuthenticatedBeaconServiceTest,
       RecordedBeaconInFaultRecoveryStartsNoJoin) {
    NextSuperframeWithBeacon();
    const uint32_t seen = engine_->SeenNetTime();
    while (service_->GetState() == ProtocolState::NORMAL_OPERATION &&
           TimeNow() < seen + 2 * security::kElectionWindow) {
        NextSuperframe();
    }
    ASSERT_EQ(service_->GetState(), ProtocolState::FAULT_RECOVERY);
    mock_->advanceTime(kInBandMs);
    const uint32_t refused = engine_->GetStats().beacon_refused;

    // The last beacon the node followed, and later ones it missed
    for (const uint32_t recorded : {seen, seen + 1, TimeNow() - 2}) {
        SCOPED_TRACE(recorded - seen);
        ASSERT_TRUE(Receive(Beacon(recorded)));
        EXPECT_EQ(service_->GetState(), ProtocolState::FAULT_RECOVERY);
        EXPECT_TRUE(engine_->gate().joined());
        EXPECT_FALSE(engine_->gate().tentative());
        EXPECT_EQ(engine_->SeenNetTime(), seen);
        EXPECT_FALSE(service_->ReceivedSyncBeaconWithin(0));
    }
    EXPECT_EQ(engine_->GetStats().beacon_refused, refused + 3);

    // The beacon of the superframe the node's clock expects: it joins again
    ASSERT_TRUE(Receive(Beacon(TimeNow())));
    EXPECT_EQ(service_->GetState(), ProtocolState::JOINING);
    EXPECT_FALSE(engine_->gate().joined());
    EXPECT_TRUE(engine_->gate().tentative());
    EXPECT_EQ(engine_->SeenNetTime(), TimeNow());
}

/**
 * The data band order with the protected beacon. The beacon carries both
 * layout flags, and a member follows the order its network announces, as
 * with the mode off.
 */
TEST_F(AuthenticatedBeaconServiceTest,
       MemberFollowsTheAnnouncedOrderInTheMode) {
    NextSuperframeWithBeacon();
    ASSERT_EQ(service_->GetDataBandOrderInUse(), DataBandOrder::ASCENDING);
    const uint32_t refused_before = service_->GetIncompatibleBeaconCount();

    NextSuperframe();
    mock_->advanceTime(kInBandMs);
    auto interleaved = SyncBeaconMessage::CreateOriginal(
        0xFFFF, kManager, kNetworkId, kTotalSlots, kSlotMs, kManager, 0, 4, 3);
    ASSERT_TRUE(interleaved.has_value());
    interleaved->SetVersioned(
        wire::MakeVerFlags(wire::kWireVersion, wire::kLayoutFlagDataBandOrder),
        config_.slots.Sanitized().ConfigHash());
    interleaved->SetNetTime(TimeNow());
    ASSERT_EQ(interleaved->GetHeader().GetLayoutFlags(),
              wire::kLayoutFlagDataBandOrder | wire::kAuthenticatedLayoutFlags);

    ASSERT_TRUE(Receive(interleaved->ToBaseMessage()));
    EXPECT_EQ(service_->GetIncompatibleBeaconCount(), refused_before);
    EXPECT_EQ(engine_->SeenNetTime(), TimeNow());
    EXPECT_EQ(service_->GetDataBandOrderInUse(), DataBandOrder::INTERLEAVED);

    // And back, when the manager announces the other order
    NextSuperframeWithBeacon();
    EXPECT_EQ(service_->GetDataBandOrderInUse(), DataBandOrder::ASCENDING);
}

/**
 * Rule B7. A late beacon counts once per network time. The same recorded
 * beacon heard twice, or ten times, in one superframe is one late beacon:
 * the member stays in its network and follows the next true beacon. Only a
 * late beacon of another network time is the second in a row.
 * Lean: not modelled.
 */
TEST_F(AuthenticatedBeaconServiceTest, SameLateBeaconHeardTwiceKeepsTheMember) {
    NextSuperframeWithBeacon();
    const uint32_t late = engine_->GetStats().beacon_late;

    NextSuperframe();
    const uint32_t start = SuperframeStart();
    mock_->advanceTime(kOutOfBandMs);
    const BaseMessage recorded = Beacon(TimeNow());
    for (int copy = 0; copy < 10; ++copy) {
        ASSERT_TRUE(Receive(recorded));
        mock_->advanceTime(400);
        ASSERT_EQ(service_->GetState(), ProtocolState::NORMAL_OPERATION)
            << copy;
    }
    EXPECT_EQ(engine_->GetStats().beacon_late, late + 1);
    EXPECT_EQ(engine_->GetStats().late_beacon_rejoins, 0u);
    EXPECT_TRUE(engine_->gate().joined());
    EXPECT_EQ(SuperframeStart(), start);

    // The true beacon of the next superframe is followed and ends the row
    NextSuperframeWithBeacon();
    EXPECT_EQ(SuperframeStart(), start + kSuperframeMs);

    // A late beacon of the superframe after it is the first of a new row
    NextSuperframe();
    mock_->advanceTime(kOutOfBandMs);
    ASSERT_TRUE(Receive(Beacon(TimeNow())));
    ASSERT_TRUE(Receive(Beacon(TimeNow())));
    EXPECT_EQ(engine_->GetStats().beacon_late, late + 2);
    EXPECT_EQ(service_->GetState(), ProtocolState::NORMAL_OPERATION);
    EXPECT_EQ(engine_->GetStats().late_beacon_rejoins, 0u);
}

/**
 * Rule B7. A copy of the manager's beacon that comes 40 ms late lies
 * inside the guard time and is followed: the schedule moves 40 ms. The
 * true beacon of the same network time, which a relay sends a slot later
 * with its delay written in it, puts the superframe earlier. Earlier is
 * the side no recorded frame can reach, so the member takes that timing
 * and the lateness it booked is given back.
 * Lean: not modelled.
 */
TEST_F(AuthenticatedBeaconServiceTest,
       TrueBeaconAfterALateCopyPutsTheMemberBack) {
    NextSuperframeWithBeacon();
    const uint32_t true_start = SuperframeStart() + kSuperframeMs;
    ASSERT_EQ(engine_->timing().shift_ms, 0);

    NextSuperframe();
    mock_->advanceTime(kInBandMs + 40);
    ASSERT_TRUE(Receive(Beacon(TimeNow())));
    const uint32_t late_by = SuperframeStart() - true_start;
    ASSERT_GE(late_by, 40u);
    ASSERT_LE(late_by, Allowance());
    ASSERT_EQ(engine_->timing().shift_ms, static_cast<int64_t>(late_by));
    const uint32_t earlier = engine_->GetStats().beacon_earlier;

    // The relay's copy of the same network time: it left one slot after
    // the true superframe start
    mock_->advanceTime(true_start + kSlotMs + kInBandMs - (late_by - 40) -
                       mock_->getTickCount());
    auto relayed = SyncBeaconMessage::CreateForwarded(
        0xFFFF, kRelay, kNetworkId, kTotalSlots, kSlotMs, kManager, 1, kSlotMs,
        0, 4);
    ASSERT_TRUE(relayed.has_value());
    relayed->SetVersioned(wire::MakeVerFlags(wire::kWireVersion, 0),
                          config_.slots.Sanitized().ConfigHash());
    relayed->SetNetTime(TimeNow());
    ASSERT_TRUE(Receive(relayed->ToBaseMessage()));
    EXPECT_EQ(SuperframeStart(), true_start);
    EXPECT_EQ(engine_->timing().shift_ms, 0);
    EXPECT_EQ(engine_->GetStats().beacon_earlier, earlier + 1);
    EXPECT_EQ(engine_->SeenNetTime(), TimeNow());
    EXPECT_EQ(service_->GetState(), ProtocolState::NORMAL_OPERATION);

    // The same copy once more moves nothing, and one that comes later
    // than the schedule does not either
    ASSERT_TRUE(Receive(relayed->ToBaseMessage()));
    mock_->advanceTime(30);
    ASSERT_TRUE(Receive(relayed->ToBaseMessage()));
    EXPECT_EQ(SuperframeStart(), true_start);
    EXPECT_EQ(engine_->GetStats().beacon_earlier, earlier + 1);

    // The member is in step with the network in the next superframe
    NextSuperframeWithBeacon();
    EXPECT_EQ(SuperframeStart(), true_start + kSuperframeMs);
}

/**
 * Rule B7. The renewal of the timing budget asks the node whose beacon the
 * member follows. That node is one beacon hop nearer to the manager, which
 * is what the answer has to show. The next hop of the route can be a node
 * at the member's own distance, whose answer would be refused every time.
 * Lean: not modelled.
 */
TEST_F(AuthenticatedBeaconServiceTest,
       RenewalAsksTheNodeWhoseBeaconIsFollowed) {
    using SlotType = types::protocols::lora_mesh::SlotAllocation::SlotType;
    service_->SetAwakeClockTolerancePpm(1000);
    const uint32_t first_request =
        3 * security::SuperframesPerRenewal(1000, kTotalSlots) / 4 + 1;
    const uint32_t asked = engine_->GetStats().timing_renewals_asked;
    for (uint32_t superframe = 1; superframe <= first_request; ++superframe) {
        NextSuperframe();
        mock_->advanceTime(kInBandMs + 10);
        // The member hears the manager through the relay only
        ASSERT_TRUE(Receive(Beacon(TimeNow(), kManager, 1)));
        ASSERT_EQ(service_->GetState(), ProtocolState::NORMAL_OPERATION);
    }
    ASSERT_TRUE(message_queue_->HasMessage(MessageType::JOIN_REQUEST));
    EXPECT_EQ(engine_->GetStats().timing_renewals_asked, asked + 1);
    auto queued = message_queue_->ExtractMessageOfType(SlotType::DISCOVERY_TX);
    ASSERT_NE(queued, nullptr);
    auto request =
        JoinRequestMessage::CreateFromSerialized(*queued->Serialize());
    ASSERT_TRUE(request.has_value());
    EXPECT_EQ(request->GetDestination(), kManager);
    EXPECT_EQ(request->GetHeader().GetSponsorAddress(), kRelay);
    EXPECT_EQ(request->GetHeader().GetNextHop(), kRelay);
}

}  // namespace test
}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher

#endif  // LORAMESHER_ENABLE_AUTHENTICATED_MODE

#endif  // ARDUINO
