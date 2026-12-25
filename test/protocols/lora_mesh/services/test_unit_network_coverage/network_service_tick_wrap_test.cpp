/**
 * @file network_service_tick_wrap_test.cpp
 * @brief Unit tests of the network service while the 32-bit tick counter wraps
 */

#include <gtest/gtest.h>

#include <memory>

#include "os/os_port.hpp"
#include "protocols/lora_mesh/services/message_queue_service.hpp"
#include "protocols/lora_mesh/services/network_service.hpp"
#include "protocols/lora_mesh/services/superframe_service.hpp"
#include "types/messages/loramesher/join_response_message.hpp"
#include "types/messages/loramesher/sync_beacon_message.hpp"

#ifdef ARDUINO

TEST(NetworkServiceTickWrapTest, SkipOnArduino) {
    GTEST_SKIP();
}

#else

#include "os/rtos_mock.hpp"

namespace loramesher {
namespace protocols {
namespace lora_mesh {
namespace test {

using ProtocolState = INetworkService::ProtocolState;

class NetworkServiceTickWrapTest : public ::testing::Test {
   protected:
    static constexpr AddressType kManager = 0x1000;
    static constexpr AddressType kMember = 0x2001;
    static constexpr uint16_t kNetworkId = 0xBEEF;
    static constexpr uint8_t kTotalSlots = 20;
    static constexpr uint16_t kSlotMs = 1000;
    static constexpr uint32_t kSuperframeMs = kTotalSlots * kSlotMs;

    void SetUp() override {
        mock_ = dynamic_cast<os::RTOSMock*>(&GetRTOS());
        ASSERT_NE(mock_, nullptr);
        mock_->SeedRandom(42);
        mock_->setTimeMode(os::RTOSMock::TimeMode::kVirtualTime);

        message_queue_ = std::make_shared<MessageQueueService>(10);
        superframe_ = std::make_shared<SuperframeService>();
        service_ = std::make_unique<NetworkService>(kMember, message_queue_,
                                                    superframe_, nullptr);
        INetworkService::NetworkConfig cfg;
        cfg.node_address = kMember;
        cfg.node_role = NodeRole::NODE_ONLY;
        cfg.max_hops = 5;
        cfg.max_packet_size = 255;
        cfg.slots.default_data_slots = 2;
        cfg.slots.max_network_nodes = 20;
        ASSERT_TRUE(service_->Configure(cfg));
    }

    void TearDown() override {
        service_.reset();
        superframe_.reset();
        message_queue_.reset();
        mock_->ResetNodeClocks();
        mock_->setTimeMode(os::RTOSMock::TimeMode::kRealTime);
    }

    /// Advance the clock until it reads @p ms before the counter wraps to
    /// zero. Called before any service starts, so no task has to follow.
    void MoveClockBeforeWrap(uint32_t ms) {
        mock_->advanceTime((0u - ms) - mock_->getTickCount());
        ASSERT_EQ(mock_->getTickCount(), 0u - ms);
    }

    bool ReceiveBeacon() {
        auto beacon = SyncBeaconMessage::CreateOriginal(
            0xFFFF, kManager, kNetworkId, kTotalSlots, kSlotMs, kManager, 0, 1,
            3);
        EXPECT_TRUE(beacon.has_value());
        return service_->ProcessReceivedMessage(beacon->ToBaseMessage(),
                                                GetRTOS().getTickCount());
    }

    /// Join through the manager's beacon; ends 1 s into a superframe
    void JoinNetwork() {
        ASSERT_TRUE(superframe_->StartSuperframe());
        ASSERT_TRUE(service_->StartDiscovery(5000));
        ASSERT_TRUE(ReceiveBeacon());
        ASSERT_EQ(service_->GetState(), ProtocolState::JOINING);

        auto response = JoinResponseMessage::Create(
            kMember, kManager, kNetworkId, 2,
            JoinResponseHeader::ResponseStatus::ACCEPTED, {}, kMember, 0, 2);
        ASSERT_TRUE(response.has_value());
        ASSERT_TRUE(
            service_->ProcessReceivedMessage(response->ToBaseMessage(), 0));
        ASSERT_EQ(service_->GetState(), ProtocolState::NORMAL_OPERATION);
    }

    /// The rest of the superframe, then the next one's start and its beacon
    /// one second later
    void RunSuperframeWithBeacon() {
        mock_->advanceTime(kSuperframeMs - 1000);
        ASSERT_TRUE(service_->HandleSuperframeStart());
        mock_->advanceTime(1000);
        ASSERT_TRUE(ReceiveBeacon());
    }

    os::RTOSMock* mock_ = nullptr;
    std::shared_ptr<MessageQueueService> message_queue_;
    std::shared_ptr<SuperframeService> superframe_;
    std::unique_ptr<NetworkService> service_;
};

TEST_F(NetworkServiceTickWrapTest, SyncBeaconsAreAcceptedAfterTheTickWraps) {
    // Beacons arrive 35 s and 15 s before the wrap, then 5 s after it and
    // every superframe from there on
    MoveClockBeforeWrap(35000);
    JoinNetwork();
    RunSuperframeWithBeacon();
    ASSERT_TRUE(service_->ReceivedSyncBeaconWithin(0));
    ASSERT_EQ(mock_->getTickCount(), 0u - 15000u);

    RunSuperframeWithBeacon();
    ASSERT_EQ(mock_->getTickCount(), 5000u);
    EXPECT_TRUE(service_->ReceivedSyncBeaconWithin(0))
        << "the first beacon after the wrap was ignored";

    for (int i = 0; i < kMaxNoReceivedSyncBeacons + 1; ++i) {
        RunSuperframeWithBeacon();
    }
    EXPECT_EQ(service_->GetMissedSyncBeaconCount(), 0u);
    EXPECT_EQ(service_->GetState(), ProtocolState::NORMAL_OPERATION);
}

TEST_F(NetworkServiceTickWrapTest, SecondBeaconOfASuperframeIsStillIgnored) {
    MoveClockBeforeWrap(4000);
    JoinNetwork();

    // Less than half a superframe after the accepted beacon, across the wrap
    mock_->advanceTime(kSuperframeMs / 2 - 1);
    ASSERT_TRUE(ReceiveBeacon());
    EXPECT_FALSE(service_->ReceivedSyncBeaconWithin(0));

    mock_->advanceTime(1);
    ASSERT_TRUE(ReceiveBeacon());
    EXPECT_TRUE(service_->ReceivedSyncBeaconWithin(0));
}

TEST_F(NetworkServiceTickWrapTest, JoinTimeoutSpanningTheTickWrapStillWaits) {
    constexpr uint32_t kJoinTimeoutMs = 10000;
    MoveClockBeforeWrap(3000);
    ASSERT_TRUE(service_->StartJoining(kManager, kJoinTimeoutMs));
    ASSERT_EQ(service_->GetState(), ProtocolState::JOINING);

    ASSERT_TRUE(service_->PerformJoining(kJoinTimeoutMs));
    EXPECT_EQ(service_->GetState(), ProtocolState::JOINING);

    mock_->advanceTime(kJoinTimeoutMs - 1);
    ASSERT_TRUE(service_->PerformJoining(kJoinTimeoutMs));
    EXPECT_EQ(service_->GetState(), ProtocolState::JOINING);

    mock_->advanceTime(1);
    ASSERT_TRUE(service_->PerformJoining(kJoinTimeoutMs));
    EXPECT_EQ(service_->GetState(), ProtocolState::FAULT_RECOVERY);
}

TEST_F(NetworkServiceTickWrapTest, BeaconReceivedAtTickZeroCounts) {
    // Beacons arrive one superframe before the wrap and exactly at the wrap
    MoveClockBeforeWrap(kSuperframeMs);
    JoinNetwork();
    RunSuperframeWithBeacon();
    ASSERT_EQ(mock_->getTickCount(), 0u);

    EXPECT_TRUE(service_->ReceivedSyncBeaconWithin(0))
        << "a beacon received at tick 0 reads as no beacon";

    // A second copy in the same superframe is still ignored
    mock_->advanceTime(kSuperframeMs / 4);
    ASSERT_TRUE(ReceiveBeacon());
    EXPECT_FALSE(service_->ReceivedSyncBeaconWithin(0));
}

TEST_F(NetworkServiceTickWrapTest, JoinPauseStaysOverAfterHalfTheTickRange) {
    constexpr uint32_t kJoinTimeoutMs = 10000;
    ASSERT_TRUE(superframe_->StartSuperframe());
    ASSERT_TRUE(service_->StartDiscovery(5000));
    ASSERT_TRUE(ReceiveBeacon());
    ASSERT_EQ(service_->GetState(), ProtocolState::JOINING);

    // The round is not answered: the node pauses for two superframes
    mock_->advanceTime(kJoinTimeoutMs);
    ASSERT_TRUE(service_->PerformJoining(kJoinTimeoutMs));
    ASSERT_EQ(service_->GetState(), ProtocolState::FAULT_RECOVERY);
    ASSERT_TRUE(ReceiveBeacon());
    ASSERT_EQ(service_->GetState(), ProtocolState::FAULT_RECOVERY)
        << "a beacon inside the pause started a join round";

    // The network goes silent. The pause ends, superframes keep starting,
    // and the network is heard again 24.86 days later.
    mock_->advanceTime(5 * kSuperframeMs);
    ASSERT_TRUE(service_->HandleSuperframeStart());
    mock_->ContinueTickCountFrom(mock_->getTickCount() + 0x80000000u);
    ASSERT_TRUE(ReceiveBeacon());
    EXPECT_EQ(service_->GetState(), ProtocolState::JOINING)
        << "the ended pause is back after half the tick range";
}

}  // namespace test
}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher

#endif  // ARDUINO
