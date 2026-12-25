/**
 * @file sync_layer_test.cpp
 * @brief Distance to the Network Manager a member counts for its sync band
 *        layer
 *
 * A member forwards the sync beacon in the slot of its own layer and
 * listens in the slot of the layer before. The layer is its hop distance
 * to the manager. The tests check that distance with and without an active
 * route.
 */

#include <gtest/gtest.h>

#include <memory>
#include <vector>

#include "os/os_port.hpp"
#include "os/rtos_mock.hpp"
#include "protocols/lora_mesh/services/message_queue_service.hpp"
#include "protocols/lora_mesh/services/network_service.hpp"
#include "protocols/lora_mesh/services/superframe_service.hpp"
#include "types/messages/loramesher/join_response_message.hpp"
#include "types/messages/loramesher/routing_table_message.hpp"
#include "types/messages/loramesher/sync_beacon_message.hpp"

#ifdef ARDUINO

TEST(SyncLayerTest, SkipOnArduino) {
    GTEST_SKIP();
}

#else

namespace loramesher {
namespace protocols {
namespace lora_mesh {
namespace test {

class SyncLayerTest : public ::testing::Test {
   protected:
    static constexpr AddressType kNodeAddress = 0x1001;
    static constexpr AddressType kManager = 0x2000;
    static constexpr AddressType kVia = 0x3003;
    static constexpr AddressType kOther = 0x4004;
    static constexpr AddressType kElsewhere = 0x5005;
    static constexpr uint16_t kNetworkId = 0xABCD;
    static constexpr uint8_t kTotalSlots = 20;
    static constexpr uint16_t kSlotDurationMs = 1000;
    static constexpr uint32_t kSuperframeMs = kTotalSlots * kSlotDurationMs;
    static constexpr uint8_t kControlSlots = 4;
    static constexpr uint32_t kRouteTimeoutMs = 180000;
    static constexpr int kSuperframesPastTheTimeout =
        (kRouteTimeoutMs + 2 * kCleanupIntervalMs) / kSuperframeMs + 2;

    using State = INetworkService::ProtocolState;
    using Status = JoinResponseHeader::ResponseStatus;

    void SetUp() override {
        mock_ = dynamic_cast<os::RTOSMock*>(&GetRTOS());
        ASSERT_NE(mock_, nullptr);
        mock_->SeedRandom(42);
        mock_->setTimeMode(os::RTOSMock::TimeMode::kVirtualTime);
        MakeService(kNodeAddress);
    }

    void TearDown() override {
        superframe_->StopSuperframe();
        service_.reset();
        superframe_.reset();
        message_queue_.reset();
        mock_->setTimeMode(os::RTOSMock::TimeMode::kRealTime);
    }

    void MakeService(AddressType address) {
        message_queue_ = std::make_shared<MessageQueueService>(10);
        superframe_ = std::make_shared<SuperframeService>();
        service_ = std::make_unique<NetworkService>(address, message_queue_,
                                                    superframe_, nullptr);
        INetworkService::NetworkConfig cfg;
        cfg.node_address = address;
        cfg.route_timeout_ms = kRouteTimeoutMs;
        cfg.node_timeout_ms = kRouteTimeoutMs + 120000;
        cfg.max_hops = 5;
        cfg.max_packet_size = 255;
        cfg.slots.default_data_slots = 2;
        cfg.slots.max_network_nodes = 20;
        ASSERT_TRUE(service_->Configure(cfg));
    }

    /// The beacon of kManager, forwarded by @p forwarder, itself @p hops
    /// hops from the manager
    void HearBeaconFrom(AddressType forwarder, uint8_t hops) {
        auto beacon = SyncBeaconMessage::CreateOriginal(
            0xFFFF, kManager, kNetworkId, kTotalSlots, kSlotDurationMs,
            kManager, 0, 5, kControlSlots);
        ASSERT_TRUE(beacon.has_value());
        for (uint8_t hop = 0; hop < hops; hop++) {
            beacon = beacon->CreateForwardedBeacon(forwarder, 0, 0);
            ASSERT_TRUE(beacon.has_value());
        }
        ASSERT_EQ(beacon->GetHopCount(), hops);
        ASSERT_TRUE(service_->ProcessReceivedMessage(beacon->ToBaseMessage(),
                                                     GetRTOS().getTickCount()));
    }

    /// A routing frame of @p neighbour that advertises @p destination at
    /// @p hops hops from it
    void HearRoutingFrame(AddressType neighbour, AddressType destination,
                          uint8_t hops) {
        RoutingTableEntry entry(destination, hops, 200, 2);
        entry.next_hop = hops == 1 ? destination : kElsewhere;
        auto frame = RoutingTableMessage::Create(0xFFFF, neighbour, kManager,
                                                 version_++, {entry});
        ASSERT_TRUE(frame.has_value());
        ASSERT_TRUE(service_->ProcessReceivedMessage(frame->ToBaseMessage(),
                                                     GetRTOS().getTickCount()));
    }

    /// Join through @p sponsor, which is @p hops hops from the manager
    void JoinThrough(AddressType sponsor, uint8_t hops) {
        service_->StartDiscovery(5000);
        HearBeaconFrom(sponsor, hops);
        ASSERT_EQ(service_->GetState(), State::JOINING);
        auto response = JoinResponseMessage::Create(
            kNodeAddress, kManager, kNetworkId, 2, Status::ACCEPTED, {},
            kNodeAddress, 0, 3);
        ASSERT_TRUE(response.has_value());
        ASSERT_TRUE(
            service_->ProcessReceivedMessage(response->ToBaseMessage(), 0));
        ASSERT_EQ(service_->GetState(), State::NORMAL_OPERATION);
    }

    bool HasActiveRouteTo(AddressType destination) {
        const auto node = service_->GetRoutingTable()->FindNode(destination);
        return node && node->is_active;
    }

    os::RTOSMock* mock_ = nullptr;
    std::shared_ptr<MessageQueueService> message_queue_;
    std::shared_ptr<SuperframeService> superframe_;
    std::unique_ptr<NetworkService> service_;
    uint8_t version_ = 0;
};

// A member that joined through a sponsor two hops out has no route to the
// manager yet. It is three hops out, by the beacon it follows.
TEST_F(SyncLayerTest, MemberWithoutARouteTakesItsLayerFromTheBeacon) {
    JoinThrough(kVia, 2);
    ASSERT_FALSE(HasActiveRouteTo(kManager));

    EXPECT_EQ(service_->GetHopDistanceToNM(), 3);
}

// An active route decides, whatever layer the beacon came from.
TEST_F(SyncLayerTest, ActiveRouteDecidesTheLayer) {
    JoinThrough(kVia, 1);
    for (int superframe = 0; superframe < 3; superframe++) {
        mock_->advanceTime(kSuperframeMs);
        HearRoutingFrame(kVia, kManager, 1);
        HearBeaconFrom(kOther, 3);
        ASSERT_TRUE(service_->HandleSuperframeStart());
    }
    ASSERT_TRUE(HasActiveRouteTo(kManager));

    EXPECT_EQ(service_->GetHopDistanceToNM(), 2);
}

// The route through kVia times out and the beacon now comes from a node
// three hops out: the member is four hops out.
TEST_F(SyncLayerTest, LayerFollowsTheBeaconOnceTheRouteIsGone) {
    JoinThrough(kVia, 1);
    for (int superframe = 0; superframe < 3; superframe++) {
        mock_->advanceTime(kSuperframeMs);
        HearRoutingFrame(kVia, kManager, 1);
        HearBeaconFrom(kVia, 1);
        ASSERT_TRUE(service_->HandleSuperframeStart());
    }
    ASSERT_EQ(service_->GetHopDistanceToNM(), 2);

    for (int superframe = 0; superframe < kSuperframesPastTheTimeout;
         superframe++) {
        mock_->advanceTime(kSuperframeMs);
        HearRoutingFrame(kOther, kElsewhere, 1);
        HearBeaconFrom(kOther, 3);
        ASSERT_TRUE(service_->HandleSuperframeStart());
        if (!HasActiveRouteTo(kManager)) {
            EXPECT_EQ(service_->GetHopDistanceToNM(), 4)
                << "superframe " << superframe;
        }
    }
    ASSERT_FALSE(HasActiveRouteTo(kManager));
    EXPECT_EQ(service_->GetState(), State::NORMAL_OPERATION);
}

}  // namespace test
}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher

#endif  // ARDUINO
