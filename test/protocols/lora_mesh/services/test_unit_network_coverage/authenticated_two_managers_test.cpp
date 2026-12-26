/**
 * @file authenticated_two_managers_test.cpp
 * @brief Two managers of one network in authenticated mode: the network time
 * of a beacon decides before the address does
 */

#include <gtest/gtest.h>

#include <memory>

#include "os/os_port.hpp"
#include "protocols/lora_mesh/services/message_queue_service.hpp"
#include "protocols/lora_mesh/services/network_service.hpp"
#include "protocols/lora_mesh/services/superframe_service.hpp"
#include "security/build_options.hpp"
#include "security/memory_security_store.hpp"
#include "security/security_engine.hpp"
#include "types/messages/loramesher/sync_beacon_message.hpp"
#include "types/messages/wire_version.hpp"

#ifdef ARDUINO

TEST(AuthenticatedTwoManagersTest, SkipOnArduino) {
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

/**
 * A manager in NETWORK_MANAGER state with its engine, some superframes into
 * its term. The service receives beacons as the protocol hands them over,
 * after the tag check.
 */
class AuthenticatedTwoManagersTest : public ::testing::Test {
   protected:
    static constexpr AddressType kSelf = 0x2000;
    static constexpr AddressType kLowManager = 0x1000;
    static constexpr AddressType kHighManager = 0x3000;
    static constexpr uint8_t kTotalSlots = 20;
    static constexpr uint16_t kSlotMs = 1000;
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
        service_ = std::make_unique<NetworkService>(kSelf, message_queue_,
                                                    superframe_, nullptr);
        config_.node_address = kSelf;
        config_.node_role = NodeRole::AUTO;
        config_.max_hops = 5;
        config_.max_packet_size = 255;
        config_.slots.default_data_slots = 2;
        config_.slots.max_network_nodes = 20;
        config_.frame_overhead = security::kTagSize;
        ASSERT_TRUE(service_->Configure(config_));

        engine_ = std::make_shared<security::SecurityEngine>(
            kSelf, std::make_shared<security::MemorySecurityStore>());
        ASSERT_TRUE(engine_->Init(kKey));
        service_->SetSecurityEngine(engine_);

        ASSERT_TRUE(superframe_->StartSuperframe());
        Result created = service_->CreateNetwork();
        ASSERT_TRUE(created) << created.GetErrorMessage();
        ASSERT_EQ(service_->GetState(), ProtocolState::NETWORK_MANAGER);
        ASSERT_TRUE(engine_->IsManager());
        network_id_ = service_->GetNetworkId();
        ASSERT_NE(network_id_, 0u);

        // Some superframes into the term, so that a beacon can be behind
        for (int i = 0; i < 6; ++i) {
            NextSuperframe();
        }
        ASSERT_EQ(security::TermOf(OwnTime()), 1u);
        ASSERT_EQ(OwnTime() & security::kSfMax, 6u);
    }

    void TearDown() override {
        service_.reset();
        superframe_.reset();
        message_queue_.reset();
        mock_->setTimeMode(os::RTOSMock::TimeMode::kRealTime);
    }

    void NextSuperframe() {
        const uint32_t duration = superframe_->GetSuperframeDuration();
        const uint32_t next_start = superframe_->GetSlotStartTime(0) + duration;
        mock_->advanceTime(next_start - mock_->getTickCount());
        ASSERT_TRUE(superframe_->HandleNewSuperframe());
        ASSERT_TRUE(service_->HandleSuperframeStart());
        mock_->advanceTime(300);
    }

    /// Network time of the superframe the manager is in
    uint32_t OwnTime() const {
        return engine_->ClockAt(GetRTOS().getTickCount());
    }

    /// A beacon of this node's network under another manager, which is
    /// alone and has the election priority of this node
    BaseMessage Beacon(AddressType manager, uint32_t net_time) {
        auto beacon = SyncBeaconMessage::CreateOriginal(
            0xFFFF, manager, network_id_, kTotalSlots, kSlotMs, manager, 0, 4,
            1);
        EXPECT_TRUE(beacon.has_value());
        beacon->SetManagerRank(64, 0);
        beacon->SetVersioned(wire::MakeVerFlags(wire::kWireVersion, 0),
                             config_.slots.Sanitized().ConfigHash());
        beacon->SetNetTime(net_time);
        return beacon->ToBaseMessage();
    }

    void Receive(const BaseMessage& message) {
        Result r =
            service_->ProcessReceivedMessage(message, GetRTOS().getTickCount());
        EXPECT_TRUE(r) << r.GetErrorMessage();
    }

    void ExpectStillManager() {
        EXPECT_EQ(service_->GetState(), ProtocolState::NETWORK_MANAGER);
        EXPECT_EQ(service_->GetNetworkManagerAddress(), kSelf);
        EXPECT_TRUE(engine_->IsManager());
    }

    void ExpectYieldedTo(AddressType manager, uint32_t net_time) {
        EXPECT_EQ(service_->GetState(), ProtocolState::JOINING);
        EXPECT_EQ(service_->GetNetworkManagerAddress(), manager);
        EXPECT_EQ(service_->GetNetworkId(), network_id_);
        EXPECT_FALSE(engine_->IsManager());
        // The node joins again, with the beacon as its tentative context
        EXPECT_TRUE(engine_->gate().tentative());
        EXPECT_FALSE(engine_->gate().joined());
        EXPECT_EQ(engine_->SeenNetTime(), net_time);
    }

    os::RTOSMock* mock_ = nullptr;
    INetworkService::NetworkConfig config_;
    std::shared_ptr<MessageQueueService> message_queue_;
    std::shared_ptr<SuperframeService> superframe_;
    std::unique_ptr<NetworkService> service_;
    std::shared_ptr<security::SecurityEngine> engine_;
    uint16_t network_id_ = 0;
};

/**
 * Rule B2 with the two-manager rule. A beacon of a lower-address manager
 * that is behind this manager's time by more than one superframe changes
 * nothing, however often it comes: a frame recorded long ago must not make
 * a manager give its network up.
 */
TEST_F(AuthenticatedTwoManagersTest, OldBeaconOfALowerAddressChangesNothing) {
    const uint32_t own_time = OwnTime();
    for (const uint32_t behind : {2u, 3u, 6u}) {
        SCOPED_TRACE(behind);
        Receive(Beacon(kLowManager, own_time - behind));
        ExpectStillManager();
        EXPECT_EQ(OwnTime(), own_time);
    }
    // A beacon of the term before
    Receive(Beacon(kLowManager, security::MakeNetTime(0, 900)));
    ExpectStillManager();

    // The manager goes on with its own time
    NextSuperframe();
    ExpectStillManager();
    EXPECT_EQ(OwnTime(), own_time + 1);
}

/**
 * Two managers at the same network time, of the same size and election
 * priority, are ordered by address, as with the mode off: the higher address yields, to a beacon of its own time or of
 * the superframe before, and joins with that beacon.
 */
TEST_F(AuthenticatedTwoManagersTest, SameTimeIsOrderedByAddress) {
    const uint32_t own_time = OwnTime();

    Receive(Beacon(kHighManager, own_time));
    ExpectStillManager();
    Receive(Beacon(kHighManager, own_time - 1));
    ExpectStillManager();
    Receive(Beacon(kHighManager, own_time + 1));
    ExpectStillManager();

    Receive(Beacon(kLowManager, own_time - 1));
    ExpectYieldedTo(kLowManager, own_time - 1);
}

TEST_F(AuthenticatedTwoManagersTest, LowerAddressAtTheSameTimeTakesTheNetwork) {
    const uint32_t own_time = OwnTime();
    Receive(Beacon(kLowManager, own_time));
    ExpectYieldedTo(kLowManager, own_time);
}

/**
 * A manager that is ahead in network time is the one the members follow
 * (rule B2), so this manager yields to it whatever the two addresses are.
 * It takes two beacons in a row, as for a member: one beacon changes
 * nothing. Lean: safe_one_beacon_changes_nothing.
 */
TEST_F(AuthenticatedTwoManagersTest, ManagerAheadInTimeTakesTheNetwork) {
    const uint32_t ahead = security::MakeNetTime(2, 40);

    Receive(Beacon(kHighManager, ahead));
    ExpectStillManager();
    EXPECT_EQ(engine_->GetStats().beacon_held, 1u);

    // Not the next beacon of that manager: held again
    NextSuperframe();
    Receive(Beacon(kHighManager, ahead + 5));
    ExpectStillManager();

    NextSuperframe();
    Receive(Beacon(kHighManager, ahead + 6));
    ExpectYieldedTo(kHighManager, ahead + 6);
}

/**
 * A single beacon ahead of a lower-address manager is held as well: the
 * address orders two managers only when their times agree.
 */
TEST_F(AuthenticatedTwoManagersTest, OneBeaconAheadOfALowerAddressIsHeld) {
    const uint32_t own_time = OwnTime();
    Receive(Beacon(kLowManager, own_time + 2));
    ExpectStillManager();
    EXPECT_EQ(OwnTime(), own_time);
}

/**
 * A forwarded copy of the manager's own beacon and a beacon without a
 * network time change nothing.
 */
TEST_F(AuthenticatedTwoManagersTest, OwnBeaconAndPlainBeaconChangeNothing) {
    const uint32_t own_time = OwnTime();
    Receive(Beacon(kSelf, own_time));
    ExpectStillManager();

    auto plain = SyncBeaconMessage::CreateOriginal(
        0xFFFF, kLowManager, network_id_, kTotalSlots, kSlotMs, kLowManager, 0,
        4, 3);
    ASSERT_TRUE(plain.has_value());
    Receive(plain->ToBaseMessage());
    ExpectStillManager();
    EXPECT_EQ(engine_->GetStats().beacon_refused, 0u);
}

}  // namespace test
}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher

#endif  // LORAMESHER_ENABLE_AUTHENTICATED_MODE

#endif  // ARDUINO
