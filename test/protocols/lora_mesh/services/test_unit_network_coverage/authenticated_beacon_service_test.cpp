/**
 * @file authenticated_beacon_service_test.cpp
 * @brief What the network service does with a sync beacon in authenticated
 * mode: which beacons a member handles and what each verdict changes
 */

#include <gtest/gtest.h>

#include <memory>

#include "os/os_port.hpp"
#include "protocols/lora_mesh/services/message_queue_service.hpp"
#include "protocols/lora_mesh/services/network_service.hpp"
#include "protocols/lora_mesh/services/superframe_service.hpp"
#include "security/memory_security_store.hpp"
#include "security/security_engine.hpp"
#include "types/messages/loramesher/join_response_message.hpp"
#include "types/messages/loramesher/sync_beacon_message.hpp"
#include "types/messages/wire_version.hpp"

#ifdef ARDUINO

TEST(AuthenticatedBeaconServiceTest, SkipOnArduino) {
    GTEST_SKIP();
}

#else

#include "os/rtos_mock.hpp"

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
    static constexpr uint32_t kInBandMs = 300;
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
        config_.versioned_beacon = true;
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
                       uint8_t hop_count = 0) {
        auto beacon = hop_count == 0
                          ? SyncBeaconMessage::CreateOriginal(
                                0xFFFF, manager, kNetworkId, kTotalSlots,
                                kSlotMs, manager, 0, 4, 3)
                          : SyncBeaconMessage::CreateForwarded(
                                0xFFFF, kRelay, kNetworkId, kTotalSlots,
                                kSlotMs, manager, hop_count, 0, 0, 4);
        EXPECT_TRUE(beacon.has_value());
        beacon->SetVersioned(wire::MakeVerFlags(wire::kWireVersion, 0),
                             config_.slots.Sanitized().ConfigHash());
        beacon->SetNetTime(net_time);
        return beacon->ToBaseMessage();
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

    // The next superframe brings no beacon in the sync slots. The beacon
    // that comes later in it is followed.
    NextSuperframe();
    mock_->advanceTime(kOutOfBandMs);
    EXPECT_FALSE(service_->HeardSyncBeaconThisSuperframe());
    ASSERT_TRUE(Receive(Beacon(TimeNow())));
    EXPECT_TRUE(service_->ReceivedSyncBeaconWithin(0));
    EXPECT_EQ(engine_->SeenNetTime(), TimeNow());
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
 * layout flags, and a member refuses a network whose data band is laid out
 * in another way than its own, after the tag check.
 */
TEST_F(AuthenticatedBeaconServiceTest, DataBandOrderMustMatchInTheMode) {
    NextSuperframeWithBeacon();
    NextSuperframe();
    mock_->advanceTime(kInBandMs);
    const uint32_t seen = engine_->SeenNetTime();
    const uint32_t refused_before = service_->GetIncompatibleBeaconCount();

    auto interleaved = SyncBeaconMessage::CreateOriginal(
        0xFFFF, kManager, kNetworkId, kTotalSlots, kSlotMs, kManager, 0, 4, 3);
    ASSERT_TRUE(interleaved.has_value());
    interleaved->SetVersioned(
        wire::MakeVerFlags(wire::kWireVersion, wire::kLayoutFlagDataBandOrder),
        config_.slots.Sanitized().ConfigHash());
    interleaved->SetNetTime(TimeNow());
    ASSERT_EQ(interleaved->GetHeader().GetLayoutFlags(),
              wire::kLayoutFlagDataBandOrder | wire::kLayoutFlagProtected);

    ASSERT_TRUE(Receive(interleaved->ToBaseMessage()));
    EXPECT_EQ(service_->GetIncompatibleBeaconCount(), refused_before + 1);
    EXPECT_EQ(engine_->SeenNetTime(), seen);
    EXPECT_FALSE(service_->ReceivedSyncBeaconWithin(0));

    // The same beacon with the node's own order is followed
    ASSERT_TRUE(Receive(Beacon(TimeNow())));
    EXPECT_EQ(service_->GetIncompatibleBeaconCount(), refused_before + 1);
    EXPECT_EQ(engine_->SeenNetTime(), TimeNow());
}

}  // namespace test
}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher

#endif  // ARDUINO
