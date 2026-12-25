/**
 * @file layout_settle_test.cpp
 * @brief Use of the data slots by a member while the superframe layout is
 *        in motion
 *
 * A member lays out its data band from the last sync beacon it followed.
 * Each test drives one NetworkService through superframes with and without
 * a beacon and asks whether it may transmit in its data slots.
 */

#include <gtest/gtest.h>

#include <memory>

#include "os/os_port.hpp"
#include "protocols/lora_mesh/services/message_queue_service.hpp"
#include "protocols/lora_mesh/services/network_service.hpp"
#include "protocols/lora_mesh/services/superframe_service.hpp"
#include "types/messages/loramesher/join_request_message.hpp"
#include "types/messages/loramesher/join_response_message.hpp"
#include "types/messages/loramesher/routing_table_message.hpp"
#include "types/messages/loramesher/sync_beacon_message.hpp"

#ifdef ARDUINO

TEST(LayoutSettleTest, SkipOnArduino) {
    GTEST_SKIP();
}

#else

#include "os/rtos_mock.hpp"

namespace loramesher {
namespace protocols {
namespace lora_mesh {
namespace test {

using ProtocolState = INetworkService::ProtocolState;

class LayoutSettleTest : public ::testing::Test {
   protected:
    static constexpr AddressType kManager = 0x1000;
    static constexpr AddressType kMember = 0x2001;
    static constexpr AddressType kJoiner = 0x2009;
    static constexpr AddressType kNeighbour = 0x2002;
    static constexpr uint16_t kNetworkId = 0xBEEF;
    static constexpr uint8_t kTotalSlots = 20;
    static constexpr uint16_t kSlotMs = 1000;
    static constexpr uint32_t kSuperframeMs = kTotalSlots * kSlotMs;
    /// Longer than the time a layout counts as in motion
    static constexpr int kManySuperframes = 8;

    void SetUp() override {
        mock_ = dynamic_cast<os::RTOSMock*>(&GetRTOS());
        ASSERT_NE(mock_, nullptr);
        mock_->SeedRandom(42);
        mock_->setTimeMode(os::RTOSMock::TimeMode::kVirtualTime);
        message_queue_ = std::make_shared<MessageQueueService>(10);
        superframe_ = std::make_shared<SuperframeService>();
    }

    void TearDown() override {
        service_.reset();
        superframe_.reset();
        message_queue_.reset();
        mock_->setTimeMode(os::RTOSMock::TimeMode::kRealTime);
    }

    void MakeService(AddressType address, NodeRole role) {
        service_ = std::make_unique<NetworkService>(address, message_queue_,
                                                    superframe_, nullptr);
        INetworkService::NetworkConfig cfg;
        cfg.node_address = address;
        cfg.node_role = role;
        cfg.max_hops = 5;
        cfg.max_packet_size = 255;
        cfg.slots.default_data_slots = 2;
        cfg.slots.max_network_nodes = 20;
        ASSERT_TRUE(service_->Configure(cfg));
    }

    bool ReceiveBeacon(uint8_t node_count = 3,
                       uint16_t total_slots = kTotalSlots) {
        auto beacon = SyncBeaconMessage::CreateOriginal(
            0xFFFF, kManager, kNetworkId, total_slots, kSlotMs, kManager, 0, 1,
            node_count);
        EXPECT_TRUE(beacon.has_value());
        return service_->ProcessReceivedMessage(beacon->ToBaseMessage(),
                                                GetRTOS().getTickCount());
    }

    /// Join through the manager's beacon; ends 1 s into a superframe
    void JoinNetwork() {
        MakeService(kMember, NodeRole::NODE_ONLY);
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

    /// The rest of the superframe and the start of the next one, 1 s in
    void StartNextSuperframe() {
        mock_->advanceTime(kSuperframeMs - 1000);
        ASSERT_TRUE(service_->HandleSuperframeStart());
        mock_->advanceTime(1000);
    }

    /// A member whose layout did not change for many superframes
    void JoinAndSettle() {
        JoinNetwork();
        for (int i = 0; i < kManySuperframes; ++i) {
            StartNextSuperframe();
            ASSERT_TRUE(ReceiveBeacon());
        }
        ASSERT_EQ(service_->GetLayoutUnsettledBeacons(), 0u);
    }

    os::RTOSMock* mock_ = nullptr;
    std::shared_ptr<MessageQueueService> message_queue_;
    std::shared_ptr<SuperframeService> superframe_;
    std::unique_ptr<NetworkService> service_;
};

TEST_F(LayoutSettleTest, SettledMemberSendsDataWithoutTheBeacon) {
    JoinAndSettle();

    // Superframes without a sync beacon in a network that does not change
    for (int i = 0; i < 3; ++i) {
        StartNextSuperframe();
        EXPECT_TRUE(service_->MayTransmitInDataSlots())
            << "superframe " << i << " without a beacon";
    }
}

TEST_F(LayoutSettleTest, NoDataWithoutTheBeaconAfterTheLayoutChanged) {
    JoinAndSettle();

    // The manager announces one node more
    StartNextSuperframe();
    ASSERT_TRUE(ReceiveBeacon(4));
    EXPECT_TRUE(service_->MayTransmitInDataSlots())
        << "the beacon of this superframe gives the layout";

    // The next beacon, which may announce yet another node, does not arrive
    StartNextSuperframe();
    EXPECT_FALSE(service_->MayTransmitInDataSlots())
        << "data sent with a layout that may be out of date";

    ASSERT_TRUE(ReceiveBeacon(5));
    EXPECT_TRUE(service_->MayTransmitInDataSlots());
}

TEST_F(LayoutSettleTest, NoDataWithoutTheBeaconAfterTheSuperframeResized) {
    JoinAndSettle();

    StartNextSuperframe();
    ASSERT_TRUE(ReceiveBeacon(3, kTotalSlots + 4));
    mock_->advanceTime(kSuperframeMs + 4 * kSlotMs - 1000);
    ASSERT_TRUE(service_->HandleSuperframeStart());
    mock_->advanceTime(1000);

    EXPECT_FALSE(service_->MayTransmitInDataSlots());
}

TEST_F(LayoutSettleTest, NoDataWithoutTheBeaconAfterAJoinWasHeard) {
    JoinAndSettle();

    // Another node asks the manager to join, in the discovery band
    mock_->advanceTime(kSuperframeMs - 3000);
    auto request = JoinRequestMessage::Create(kManager, kJoiner, 2);
    ASSERT_TRUE(request.has_value());
    ASSERT_TRUE(service_->ProcessReceivedMessage(request->ToBaseMessage(), 0));
    EXPECT_TRUE(service_->MayTransmitInDataSlots());

    // The beacon of the superframe in which the manager adds the control
    // slot of the new node does not arrive
    mock_->advanceTime(2000);
    ASSERT_TRUE(service_->HandleSuperframeStart());
    mock_->advanceTime(1000);
    EXPECT_FALSE(service_->MayTransmitInDataSlots());
}

TEST_F(LayoutSettleTest, NoDataWithoutTheBeaconAfterTheManagerAdmittedANode) {
    JoinAndSettle();

    auto response = JoinResponseMessage::Create(
        kJoiner, kManager, kNetworkId, 2,
        JoinResponseHeader::ResponseStatus::ACCEPTED, {}, kJoiner, 0, 3);
    ASSERT_TRUE(response.has_value());
    ASSERT_TRUE(service_->ProcessReceivedMessage(response->ToBaseMessage(), 0));

    StartNextSuperframe();
    EXPECT_FALSE(service_->MayTransmitInDataSlots());
}

TEST_F(LayoutSettleTest, NoDataWithoutTheBeaconAfterARouteBeyondTheBand) {
    JoinAndSettle();

    // A neighbour reports control slot 3: the band of 3 slots has grown
    auto table = RoutingTableMessage::Create(0xFFFF, kNeighbour, kManager, 1,
                                             {}, 0, 2, 3);
    ASSERT_TRUE(table.has_value());
    ASSERT_TRUE(service_->ProcessReceivedMessage(table->ToBaseMessage(), 0));

    StartNextSuperframe();
    EXPECT_FALSE(service_->MayTransmitInDataSlots());
}

TEST_F(LayoutSettleTest, RouteInsideTheBandLeavesTheLayoutSettled) {
    JoinAndSettle();

    auto table = RoutingTableMessage::Create(0xFFFF, kNeighbour, kManager, 1,
                                             {}, 0, 2, 1);
    ASSERT_TRUE(table.has_value());
    ASSERT_TRUE(service_->ProcessReceivedMessage(table->ToBaseMessage(), 0));

    EXPECT_EQ(service_->GetLayoutUnsettledBeacons(), 0u);
}

TEST_F(LayoutSettleTest, LayoutSettlesAgainAfterUnchangedBeacons) {
    JoinAndSettle();
    StartNextSuperframe();
    ASSERT_TRUE(ReceiveBeacon(4));
    ASSERT_GT(service_->GetLayoutUnsettledBeacons(), 0u);

    int beacons = 0;
    while (service_->GetLayoutUnsettledBeacons() > 0 && beacons < 20) {
        StartNextSuperframe();
        ASSERT_TRUE(ReceiveBeacon(4));
        ++beacons;
    }
    EXPECT_EQ(beacons, 2);

    StartNextSuperframe();
    EXPECT_TRUE(service_->MayTransmitInDataSlots());
}

TEST_F(LayoutSettleTest, MemberThatHearsNoBeaconAfterAChangeStaysSilent) {
    JoinAndSettle();
    StartNextSuperframe();
    ASSERT_TRUE(ReceiveBeacon(4));

    // The member lost the network: it sends no data with the layout it
    // holds, however long that lasts
    for (int i = 0; i < 2 * kManySuperframes; ++i) {
        StartNextSuperframe();
        if (service_->GetState() != ProtocolState::NORMAL_OPERATION) {
            break;
        }
        EXPECT_FALSE(service_->MayTransmitInDataSlots())
            << "superframe " << i << " without a beacon";
    }
    EXPECT_NE(service_->GetState(), ProtocolState::NORMAL_OPERATION);
}

TEST_F(LayoutSettleTest, RefusedJoinOfAnotherNodeLeavesTheLayoutSettled) {
    JoinAndSettle();

    auto response = JoinResponseMessage::Create(
        kJoiner, kManager, kNetworkId, 0,
        JoinResponseHeader::ResponseStatus::CAPACITY_EXCEEDED, {}, kJoiner);
    ASSERT_TRUE(response.has_value());
    ASSERT_TRUE(service_->ProcessReceivedMessage(response->ToBaseMessage(), 0));

    EXPECT_EQ(service_->GetLayoutUnsettledBeacons(), 0u);
}

TEST_F(LayoutSettleTest, ManagerIsNeverHeldBack) {
    MakeService(kManager, NodeRole::NETWORK_MANAGER);
    ASSERT_TRUE(superframe_->StartSuperframe());
    ASSERT_TRUE(service_->CreateNetwork());
    ASSERT_EQ(service_->GetState(), ProtocolState::NETWORK_MANAGER);

    auto request = JoinRequestMessage::Create(kManager, kJoiner, 2);
    ASSERT_TRUE(request.has_value());
    ASSERT_TRUE(service_->ProcessReceivedMessage(request->ToBaseMessage(), 0));
    mock_->advanceTime(kSuperframeMs);
    ASSERT_TRUE(service_->HandleSuperframeStart());

    EXPECT_TRUE(service_->MayTransmitInDataSlots());
}

}  // namespace test
}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher

#endif  // ARDUINO
