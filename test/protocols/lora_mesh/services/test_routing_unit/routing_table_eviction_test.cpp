/**
 * @file routing_table_eviction_test.cpp
 * @brief Unit tests for the eviction of a node from a full routing table
 */

#include <gtest/gtest.h>

#include <memory>
#include <vector>

#include "protocols/lora_mesh/routing/distance_vector_routing_table.hpp"
#include "types/protocols/lora_mesh/network_node_route.hpp"

namespace loramesher {
namespace test {

using protocols::lora_mesh::DistanceVectorRoutingTable;

class RoutingTableEvictionTest : public ::testing::Test {
   protected:
    static constexpr AddressType kLocalAddress = 0x1000;
    static constexpr AddressType kNeighbor1 = 0x1001;
    static constexpr AddressType kNeighbor2 = 0x1002;
    static constexpr AddressType kNeighbor3 = 0x1003;
    static constexpr AddressType kNeighbor4 = 0x1004;
    static constexpr AddressType kRemoteA = 0x2000;
    static constexpr AddressType kRemoteB = 0x2001;
    static constexpr AddressType kRemoteC = 0x2002;
    static constexpr uint8_t kMaxHops = 10;
    static constexpr uint8_t kQuality = 200;

    void SetUp() override {
        routing_table_ =
            std::make_unique<DistanceVectorRoutingTable>(kLocalAddress);
        routing_table_->SetMaxNodes(3);
    }

    void TearDown() override { routing_table_.reset(); }

    void AddDirectNeighbor(AddressType neighbor, uint32_t time) {
        routing_table_->UpdateRoute(neighbor, neighbor, 1, kQuality, 0, 0,
                                    time);
    }

    /// Entry of a neighbour's table for a destination it reaches directly
    static RoutingTableEntry HeardDirectly(AddressType destination) {
        RoutingTableEntry entry;
        entry.destination = destination;
        entry.hop_count = 1;
        entry.link_quality = kQuality;
        entry.next_hop = destination;
        return entry;
    }

    std::unique_ptr<DistanceVectorRoutingTable> routing_table_;
};

/**
 * @brief After the millisecond counter wraps, the entry seen longest ago is
 * the one with the largest raw timestamp. It is the one evicted.
 */
TEST_F(RoutingTableEvictionTest, EvictsLongestUnseenNodeAcrossTickWrap) {
    AddDirectNeighbor(kNeighbor1, 0xFFFE0000u);  // 135 s before the wrap
    AddDirectNeighbor(kNeighbor2, 0xFFFFF000u);  // 4 s before the wrap
    AddDirectNeighbor(kNeighbor3, 4000u);        // 4 s after the wrap
    ASSERT_EQ(routing_table_->GetSize(), 3u);

    AddDirectNeighbor(kNeighbor4, 5000u);

    EXPECT_EQ(routing_table_->GetSize(), 3u);
    EXPECT_FALSE(routing_table_->IsNodePresent(kNeighbor1))
        << "The node seen longest ago must be evicted";
    EXPECT_TRUE(routing_table_->IsNodePresent(kNeighbor2));
    EXPECT_TRUE(routing_table_->IsNodePresent(kNeighbor3))
        << "The most recently seen node was evicted";
    EXPECT_TRUE(routing_table_->IsNodePresent(kNeighbor4));
}

/**
 * @brief A routing table that brings one destination more than the table can
 * hold does not evict the neighbour that sent it.
 */
TEST_F(RoutingTableEvictionTest, KeepsSenderOfTheTableBeingProcessed) {
    constexpr uint32_t kStart = 1'000'000;
    routing_table_->ProcessRoutingTableMessage(
        kNeighbor1,
        std::vector<RoutingTableEntry>{HeardDirectly(kRemoteA),
                                       HeardDirectly(kRemoteB)},
        kStart, kQuality, kMaxHops);
    ASSERT_EQ(routing_table_->GetSize(), 3u);
    ASSERT_TRUE(routing_table_->IsNodePresent(kNeighbor1));

    routing_table_->ProcessRoutingTableMessage(
        kNeighbor1,
        std::vector<RoutingTableEntry>{HeardDirectly(kRemoteA),
                                       HeardDirectly(kRemoteB),
                                       HeardDirectly(kRemoteC)},
        kStart + 1000, kQuality, kMaxHops);

    EXPECT_EQ(routing_table_->GetSize(), 3u);
    EXPECT_TRUE(routing_table_->IsNodePresent(kNeighbor1))
        << "The sender of the table was evicted while its table was processed";
    for (const auto& node : routing_table_->GetNodesCopy()) {
        if (node.routing_entry.hop_count > 1) {
            EXPECT_TRUE(routing_table_->IsNodePresent(node.next_hop))
                << "Route to 0x" << std::hex << node.routing_entry.destination
                << " goes through a neighbour that is not in the table";
        }
    }
}

}  // namespace test
}  // namespace loramesher
