/**
 * @file beacon_route_refresh_test.cpp
 * @brief Which sync beacons keep a member's route to the Network Manager
 *        alive
 *
 * A member holds a route to the manager through one neighbour and hears the
 * forwarded sync beacon of every superframe. The tests let the neighbour of
 * the route stop advertising the manager and check whether the route times
 * out, depending on which neighbour forwards the beacon.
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

TEST(BeaconRouteRefreshTest, SkipOnArduino) {
    GTEST_SKIP();
}

#else

namespace loramesher {
namespace protocols {
namespace lora_mesh {
namespace test {

class BeaconRouteRefreshTest : public ::testing::Test {
   protected:
    static constexpr AddressType kNodeAddress = 0x1001;
    static constexpr AddressType kManager = 0x2000;
    /// Neighbour the route to the manager goes through
    static constexpr AddressType kVia = 0x3003;
    /// Another neighbour, as far from the manager as kVia
    static constexpr AddressType kOther = 0x4004;
    static constexpr AddressType kElsewhere = 0x5005;
    static constexpr uint16_t kNetworkId = 0xABCD;
    static constexpr uint8_t kTotalSlots = 20;
    static constexpr uint16_t kSlotDurationMs = 1000;
    static constexpr uint32_t kSuperframeMs = kTotalSlots * kSlotDurationMs;
    /// Control slots the beacon announces, this node holds index 3
    static constexpr uint8_t kControlSlots = 4;
    static constexpr uint32_t kRouteTimeoutMs = 180000;
    /// Longer than the route timeout and one cleanup interval
    static constexpr int kSuperframesPastTheTimeout =
        (kRouteTimeoutMs + 2 * kCleanupIntervalMs) / kSuperframeMs + 2;

    using State = INetworkService::ProtocolState;
    using Status = JoinResponseHeader::ResponseStatus;

    void SetUp() override {
        mock_ = dynamic_cast<os::RTOSMock*>(&GetRTOS());
        ASSERT_NE(mock_, nullptr);
        mock_->SeedRandom(42);
        mock_->setTimeMode(os::RTOSMock::TimeMode::kVirtualTime);

        message_queue_ = std::make_shared<MessageQueueService>(10);
        superframe_ = std::make_shared<SuperframeService>();
        service_ = std::make_unique<NetworkService>(
            kNodeAddress, message_queue_, superframe_, nullptr);

        INetworkService::NetworkConfig cfg;
        cfg.node_address = kNodeAddress;
        cfg.route_timeout_ms = kRouteTimeoutMs;
        cfg.node_timeout_ms = kRouteTimeoutMs + 120000;
        cfg.max_hops = 5;
        cfg.max_packet_size = 255;
        cfg.slots.default_data_slots = 2;
        cfg.slots.max_network_nodes = 20;
        ASSERT_TRUE(service_->Configure(cfg));
    }

    void TearDown() override {
        superframe_->StopSuperframe();
        service_.reset();
        superframe_.reset();
        message_queue_.reset();
        mock_->setTimeMode(os::RTOSMock::TimeMode::kRealTime);
    }

    /// The beacon of kManager, forwarded by @p forwarder one hop from it
    void HearBeaconFrom(AddressType forwarder) {
        auto original = SyncBeaconMessage::CreateOriginal(
            0xFFFF, kManager, kNetworkId, kTotalSlots, kSlotDurationMs,
            kManager, 0, 2, kControlSlots);
        ASSERT_TRUE(original.has_value());
        auto beacon = original->CreateForwardedBeacon(forwarder, 0, 0);
        ASSERT_TRUE(beacon.has_value());
        ASSERT_TRUE(service_->ProcessReceivedMessage(beacon->ToBaseMessage(),
                                                     GetRTOS().getTickCount()));
    }

    /// A routing frame of @p neighbour that advertises @p destination, which
    /// it hears itself
    void HearRoutingFrame(AddressType neighbour, AddressType destination) {
        RoutingTableEntry entry(destination, 1, 200, 2);
        entry.next_hop = destination;
        auto frame = RoutingTableMessage::Create(0xFFFF, neighbour, kManager,
                                                 version_++, {entry});
        ASSERT_TRUE(frame.has_value());
        ASSERT_TRUE(service_->ProcessReceivedMessage(frame->ToBaseMessage(),
                                                     GetRTOS().getTickCount()));
    }

    /// Join through kVia and learn the route to the manager from it
    void JoinWithRouteThroughVia() {
        service_->StartDiscovery(5000);
        HearBeaconFrom(kVia);
        ASSERT_EQ(service_->GetState(), State::JOINING);
        auto response = JoinResponseMessage::Create(
            kNodeAddress, kManager, kNetworkId, 2, Status::ACCEPTED, {},
            kNodeAddress, 0, 3);
        ASSERT_TRUE(response.has_value());
        ASSERT_TRUE(
            service_->ProcessReceivedMessage(response->ToBaseMessage(), 0));
        ASSERT_EQ(service_->GetState(), State::NORMAL_OPERATION);

        for (int superframe = 0; superframe < 4; superframe++) {
            mock_->advanceTime(kSuperframeMs);
            HearBeaconFrom(kVia);
            HearRoutingFrame(kVia, kManager);
            HearRoutingFrame(kOther, kElsewhere);
            ASSERT_TRUE(service_->HandleSuperframeStart());
        }
        ASSERT_EQ(ManagerNextHop(), kVia);
    }

    /// Next hop of the active route to the manager, 0 without one
    AddressType ManagerNextHop() {
        const auto node = service_->GetRoutingTable()->FindNode(kManager);
        return node && node->is_active ? node->next_hop : 0;
    }

    os::RTOSMock* mock_ = nullptr;
    std::shared_ptr<MessageQueueService> message_queue_;
    std::shared_ptr<SuperframeService> superframe_;
    std::unique_ptr<NetworkService> service_;
    uint8_t version_ = 0;
};

// kVia has lost its own route to the manager and no longer advertises it.
// The beacon still arrives, forwarded by kOther.
TEST_F(BeaconRouteRefreshTest, BeaconOfAnotherNeighbourDoesNotKeepTheRoute) {
    JoinWithRouteThroughVia();

    for (int superframe = 0; superframe < kSuperframesPastTheTimeout;
         superframe++) {
        mock_->advanceTime(kSuperframeMs);
        HearBeaconFrom(kOther);
        HearRoutingFrame(kVia, kElsewhere);
        HearRoutingFrame(kOther, kElsewhere);
        ASSERT_TRUE(service_->HandleSuperframeStart());
    }

    EXPECT_EQ(ManagerNextHop(), 0);
    EXPECT_EQ(service_->GetState(), State::NORMAL_OPERATION);
}

// The same, and kOther advertises the manager at the same distance: once
// the route through kVia has timed out the node takes the one of kOther.
TEST_F(BeaconRouteRefreshTest, RouteMovesToTheNeighbourThatStillHasOne) {
    JoinWithRouteThroughVia();

    for (int superframe = 0; superframe < kSuperframesPastTheTimeout + 4;
         superframe++) {
        mock_->advanceTime(kSuperframeMs);
        HearBeaconFrom(kOther);
        HearRoutingFrame(kVia, kElsewhere);
        HearRoutingFrame(kOther, kManager);
        ASSERT_TRUE(service_->HandleSuperframeStart());
    }

    EXPECT_EQ(ManagerNextHop(), kOther);
}

// The beacon forwarded by the neighbour of the route keeps the route, also
// in superframes without a routing frame of that neighbour.
TEST_F(BeaconRouteRefreshTest, BeaconOfTheNextHopKeepsTheRoute) {
    JoinWithRouteThroughVia();

    for (int superframe = 0; superframe < kSuperframesPastTheTimeout;
         superframe++) {
        mock_->advanceTime(kSuperframeMs);
        HearBeaconFrom(kVia);
        HearRoutingFrame(kVia, kElsewhere);
        ASSERT_TRUE(service_->HandleSuperframeStart());
    }

    EXPECT_EQ(ManagerNextHop(), kVia);
}

}  // namespace test
}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher

#endif  // ARDUINO
