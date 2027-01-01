/**
 * @file routing_table_timeout_cascade_test.cpp
 * @brief Unit tests for routes through a direct neighbour that times out
 *
 * Checks that RemoveInactiveNodes() leaves no active multi-hop route whose
 * next hop it has just marked inactive.
 */

#include <gtest/gtest.h>

#include <memory>
#include <optional>
#include <vector>

#include "protocols/lora_mesh/routing/distance_vector_routing_table.hpp"
#include "types/protocols/lora_mesh/network_node_route.hpp"

namespace loramesher {
namespace test {

using protocols::lora_mesh::DistanceVectorRoutingTable;

class RoutingTableTimeoutCascadeTest : public ::testing::Test {
   protected:
    static constexpr AddressType kLocalAddress = 0x1000;
    static constexpr AddressType kNeighbor1 = 0x1001;
    static constexpr AddressType kNeighbor2 = 0x1002;
    static constexpr AddressType kRemoteNode = 0x2000;
    static constexpr AddressType kOtherRemote = 0x2001;
    static constexpr uint32_t kStart = 1'000'000;
    static constexpr uint32_t kRouteTimeoutMs = 180'000;
    static constexpr uint32_t kNodeTimeoutMs = 300'000;
    static constexpr uint8_t kMaxHops = 10;
    static constexpr uint8_t kQuality = 200;

    void SetUp() override {
        routing_table_ =
            std::make_unique<DistanceVectorRoutingTable>(kLocalAddress);
    }

    void TearDown() override { routing_table_.reset(); }

    /// Entry of a neighbour's table for a destination it reaches directly
    static RoutingTableEntry HeardDirectly(AddressType destination) {
        RoutingTableEntry entry;
        entry.destination = destination;
        entry.hop_count = 1;
        entry.link_quality = kQuality;
        entry.next_hop = destination;
        return entry;
    }

    void ReceiveTable(AddressType source,
                      const std::vector<RoutingTableEntry>& entries,
                      uint32_t time) {
        routing_table_->ProcessRoutingTableMessage(source, entries, time,
                                                   kQuality, kMaxHops);
    }

    bool IsActive(AddressType destination) const {
        auto node = routing_table_->FindNode(destination);
        return node.has_value() && node->is_active;
    }

    std::unique_ptr<DistanceVectorRoutingTable> routing_table_;
};

/**
 * @brief A route kept fresh on its own (as sync beacons do for the route to
 * the network manager) goes inactive together with the neighbour it runs
 * through when that neighbour times out.
 */
TEST_F(RoutingTableTimeoutCascadeTest,
       RefreshedRouteGoesInactiveWithItsTimedOutNextHop) {
    ReceiveTable(kNeighbor1, {HeardDirectly(kRemoteNode)}, kStart);
    ASSERT_EQ(routing_table_->FindNextHop(kRemoteNode), kNeighbor1);

    ASSERT_TRUE(routing_table_->RefreshRoute(kRemoteNode, kStart + 150'000));

    routing_table_->RemoveInactiveNodes(kStart + kRouteTimeoutMs + 1000,
                                        kRouteTimeoutMs, kNodeTimeoutMs);

    ASSERT_FALSE(IsActive(kNeighbor1));
    EXPECT_FALSE(IsActive(kRemoteNode))
        << "Route still active through a neighbour that timed out";
    EXPECT_EQ(routing_table_->FindNextHop(kRemoteNode), 0);
}

/**
 * @brief The same holds when the route was last confirmed by an explicit
 * route update after its next hop was last heard.
 */
TEST_F(RoutingTableTimeoutCascadeTest,
       UpdatedRouteGoesInactiveWithItsTimedOutNextHop) {
    ReceiveTable(kNeighbor1, {HeardDirectly(kRemoteNode)}, kStart);
    ASSERT_EQ(routing_table_->FindNextHop(kRemoteNode), kNeighbor1);

    routing_table_->UpdateRoute(kNeighbor1, kRemoteNode, 2, kQuality, 0, 0,
                                kStart + 150'000);

    routing_table_->RemoveInactiveNodes(kStart + kRouteTimeoutMs + 1000,
                                        kRouteTimeoutMs, kNodeTimeoutMs);

    ASSERT_FALSE(IsActive(kNeighbor1));
    EXPECT_FALSE(IsActive(kRemoteNode))
        << "Route still active through a neighbour that timed out";
    EXPECT_EQ(routing_table_->FindNextHop(kRemoteNode), 0);
}

/**
 * @brief Routes through a neighbour that is still heard are not affected by
 * the timeout of another neighbour.
 */
TEST_F(RoutingTableTimeoutCascadeTest,
       TimeoutLeavesRoutesThroughOtherNeighboursActive) {
    ReceiveTable(kNeighbor1, {HeardDirectly(kRemoteNode)}, kStart);
    ReceiveTable(kNeighbor2, {HeardDirectly(kOtherRemote)}, kStart);
    ReceiveTable(kNeighbor2, {HeardDirectly(kOtherRemote)}, kStart + 150'000);
    ASSERT_TRUE(routing_table_->RefreshRoute(kRemoteNode, kStart + 150'000));

    routing_table_->RemoveInactiveNodes(kStart + kRouteTimeoutMs + 1000,
                                        kRouteTimeoutMs, kNodeTimeoutMs);

    EXPECT_FALSE(IsActive(kNeighbor1));
    EXPECT_FALSE(IsActive(kRemoteNode));
    EXPECT_TRUE(IsActive(kNeighbor2));
    EXPECT_TRUE(IsActive(kOtherRemote));
    EXPECT_EQ(routing_table_->FindNextHop(kOtherRemote), kNeighbor2);
}

}  // namespace test
}  // namespace loramesher
