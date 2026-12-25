/**
 * @file network_depth_test.cpp
 * @brief Network depth a manager announces while the hop counts in its
 *        routing table change
 *
 * The depth sets the number of sync slots and so the superframe length of
 * every node. Each test builds a manager, puts routes in its routing table
 * and reads the depth of the sync beacon queued at a superframe start.
 */

#include <gtest/gtest.h>

#include <memory>

#include "protocols/lora_mesh/services/message_queue_service.hpp"
#include "protocols/lora_mesh/services/network_service.hpp"
#include "protocols/lora_mesh/services/superframe_service.hpp"
#include "types/messages/loramesher/sync_beacon_message.hpp"

namespace loramesher {
namespace protocols {
namespace lora_mesh {
namespace test {

class NetworkDepthTest : public ::testing::Test {
   protected:
    using SlotType = types::protocols::lora_mesh::SlotAllocation::SlotType;

    static constexpr AddressType kManager = 0x1001;
    static constexpr AddressType kNear = 0x2002;
    static constexpr AddressType kFar = 0x3003;
    static constexpr AddressType kOther = 0x4004;

    void SetUp() override {
        message_queue_ = std::make_shared<MessageQueueService>(10);
        superframe_ = std::make_shared<SuperframeService>();
        service_ = std::make_unique<NetworkService>(kManager, message_queue_,
                                                    superframe_, nullptr);
        INetworkService::NetworkConfig cfg;
        cfg.node_address = kManager;
        cfg.hello_interval_ms = 1000;
        // Shorter than one superframe: a farther hop count counts after
        // the lower limit of 4 superframes
        cfg.route_timeout_ms = 5000;
        cfg.node_timeout_ms = 10000;
        cfg.max_hops = 5;
        cfg.max_packet_size = 255;
        cfg.slots.default_data_slots = 2;
        cfg.slots.max_network_nodes = 20;
        ASSERT_TRUE(service_->Configure(cfg));
        ASSERT_TRUE(superframe_->StartSuperframe());
        ASSERT_TRUE(service_->CreateNetwork());
        // A direct neighbour: depth 1
        ASSERT_TRUE(service_->UpdateRouteEntry(kNear, kNear, 0, 200, 2, 0));
    }

    void TearDown() override {
        superframe_->StopSuperframe();
        service_.reset();
        superframe_.reset();
        message_queue_.reset();
    }

    /// Route to @p node at @p hops hops, through the direct neighbour
    void SetHops(AddressType node, uint8_t hops) {
        // A fresh entry, so the table takes any hop count
        service_->GetRoutingTable()->RemoveNode(node);
        service_->UpdateRouteEntry(kNear, node, static_cast<uint8_t>(hops - 1),
                                   200, 2, 0);
        uint8_t stored = 0;
        for (const auto& entry : service_->GetNetworkNodes()) {
            if (entry.GetAddress() == node) {
                stored = entry.routing_entry.hop_count;
            }
        }
        ASSERT_EQ(stored, hops);
    }

    /// Depth in the sync beacon of the next superframe
    int DepthAfterSuperframeStart() {
        EXPECT_TRUE(service_->HandleSuperframeStart());
        EXPECT_TRUE(service_->SendSyncBeacon());
        auto queued =
            message_queue_->ExtractMessageOfType(SlotType::SYNC_BEACON_TX);
        if (!queued) {
            ADD_FAILURE() << "no sync beacon queued";
            return -1;
        }
        auto beacon = SyncBeaconMessage::CreateFromBaseMessage(*queued);
        if (!beacon) {
            ADD_FAILURE() << "queued frame is not a sync beacon";
            return -1;
        }
        return beacon->GetMaxHops();
    }

    std::shared_ptr<MessageQueueService> message_queue_;
    std::shared_ptr<SuperframeService> superframe_;
    std::unique_ptr<NetworkService> service_;
};

TEST_F(NetworkDepthTest, NodeSeenForTheFirstTimeCountsAtOnce) {
    ASSERT_EQ(DepthAfterSuperframeStart(), 1);
    SetHops(kFar, 3);
    EXPECT_EQ(DepthAfterSuperframeStart(), 3);
}

// The hop count of a node that left climbs while its neighbours advertise
// the route to each other, until the route expires
TEST_F(NetworkDepthTest, ClimbingHopCountOfAKnownNodeDoesNotCount) {
    SetHops(kFar, 2);
    ASSERT_EQ(DepthAfterSuperframeStart(), 2);

    SetHops(kFar, 3);
    EXPECT_EQ(DepthAfterSuperframeStart(), 2);
    SetHops(kFar, 4);
    EXPECT_EQ(DepthAfterSuperframeStart(), 2);
    SetHops(kFar, 5);
    EXPECT_EQ(DepthAfterSuperframeStart(), 2);
}

TEST_F(NetworkDepthTest, NodeThatStaysFartherCountsAfterTheRouteTimeout) {
    SetHops(kFar, 2);
    ASSERT_EQ(DepthAfterSuperframeStart(), 2);

    SetHops(kFar, 3);
    for (int superframe = 0; superframe < 3; superframe++) {
        EXPECT_EQ(DepthAfterSuperframeStart(), 2);
    }
    EXPECT_EQ(DepthAfterSuperframeStart(), 3);
}

TEST_F(NetworkDepthTest, RouteThatFlapsBetweenTwoHopCountsKeepsTheDepth) {
    SetHops(kFar, 2);
    ASSERT_EQ(DepthAfterSuperframeStart(), 2);

    for (int round = 0; round < 12; round++) {
        SetHops(kFar, round % 2 == 0 ? 3 : 2);
        EXPECT_EQ(DepthAfterSuperframeStart(), 2);
    }
}

// A route that expired comes back while other nodes still advertise it to
// each other with a climbing hop count
TEST_F(NetworkDepthTest, NodeThatExpiresAndReturnsFartherKeepsItsHopCount) {
    SetHops(kFar, 2);
    ASSERT_EQ(DepthAfterSuperframeStart(), 2);

    ASSERT_TRUE(service_->GetRoutingTable()->RemoveNode(kFar));
    EXPECT_EQ(DepthAfterSuperframeStart(), 2);
    SetHops(kFar, 4);
    EXPECT_EQ(DepthAfterSuperframeStart(), 2);
    SetHops(kFar, 2);
    EXPECT_EQ(DepthAfterSuperframeStart(), 2);
}

TEST_F(NetworkDepthTest, ShallowerDepthIsAnnouncedAfterEightSuperframes) {
    SetHops(kFar, 3);
    ASSERT_EQ(DepthAfterSuperframeStart(), 3);

    SetHops(kFar, 2);
    for (int superframe = 0; superframe < 7; superframe++) {
        EXPECT_EQ(DepthAfterSuperframeStart(), 3);
    }
    EXPECT_EQ(DepthAfterSuperframeStart(), 2);
}

TEST_F(NetworkDepthTest, DepthThatComesBackWithinEightSuperframesNeverLeft) {
    SetHops(kFar, 3);
    ASSERT_EQ(DepthAfterSuperframeStart(), 3);

    for (int round = 0; round < 3; round++) {
        SetHops(kFar, 2);
        for (int superframe = 0; superframe < 5; superframe++) {
            EXPECT_EQ(DepthAfterSuperframeStart(), 3);
        }
        // Another node at three hops, for one superframe
        const AddressType visitor = static_cast<AddressType>(kOther + round);
        SetHops(visitor, 3);
        EXPECT_EQ(DepthAfterSuperframeStart(), 3);
        ASSERT_TRUE(service_->GetRoutingTable()->RemoveNode(visitor));
    }
}

}  // namespace test
}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher
