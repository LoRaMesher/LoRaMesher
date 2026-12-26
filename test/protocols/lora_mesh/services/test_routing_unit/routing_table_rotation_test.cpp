/**
 * @file routing_table_rotation_test.cpp
 * @brief Unit tests for routing-table broadcast slicing
 *
 * Exercises DistanceVectorRoutingTable::GetNextBroadcastSlice() — the
 * rotation cursor used by NetworkService to fit routing broadcasts
 * within the per-frame entry budget at high spreading factors. The cursor
 * moves on only when NotifyLocalRoutingBroadcast() reports the slice sent.
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <set>
#include <vector>

#include "protocols/lora_mesh/routing/distance_vector_routing_table.hpp"
#include "types/protocols/lora_mesh/network_node_route.hpp"

namespace loramesher {
namespace test {

using protocols::lora_mesh::DistanceVectorRoutingTable;

class RoutingTableRotationTest : public ::testing::Test {
   protected:
    static constexpr AddressType kLocalAddress = 0x1000;
    static constexpr uint32_t kCurrentTime = 1'000'000;
    static constexpr uint8_t kMaxHops = 10;
    static constexpr uint8_t kQuality = 200;

    void SetUp() override {
        routing_table_ =
            std::make_unique<DistanceVectorRoutingTable>(kLocalAddress);
    }

    void TearDown() override { routing_table_.reset(); }

    void AddDirectNeighbor(AddressType neighbor) {
        routing_table_->UpdateRoute(neighbor, neighbor, 1, kQuality, 0, 0,
                                    kCurrentTime);
    }

    void SeedActiveRoutes(size_t count, AddressType base = 0x2000) {
        for (size_t i = 0; i < count; ++i) {
            AddDirectNeighbor(static_cast<AddressType>(base + i));
        }
    }

    void AddGateway(AddressType neighbor, uint8_t capabilities = 0x01) {
        routing_table_->UpdateRoute(neighbor, neighbor, 1, kQuality, 0,
                                    capabilities, kCurrentTime);
    }

    /// Build the next slice and report it transmitted
    auto SendSlice(AddressType exclude, size_t max_entries) {
        auto slice =
            routing_table_->GetNextBroadcastSlice(exclude, max_entries);
        routing_table_->NotifyLocalRoutingBroadcast();
        return slice;
    }

    std::unique_ptr<DistanceVectorRoutingTable> routing_table_;
};

TEST_F(RoutingTableRotationTest, UnsentSliceIsBuiltAgain) {
    SeedActiveRoutes(9);

    // A slice whose transmission was skipped must not be lost: the next
    // broadcast carries the same routes
    auto skipped = routing_table_->GetNextBroadcastSlice(kLocalAddress, 3);
    auto retried = routing_table_->GetNextBroadcastSlice(kLocalAddress, 3);
    ASSERT_EQ(skipped.size(), 3u);
    ASSERT_EQ(retried.size(), 3u);
    for (size_t i = 0; i < skipped.size(); ++i) {
        EXPECT_EQ(retried[i].destination, skipped[i].destination);
    }

    // Once sent, the rotation moves on
    routing_table_->NotifyLocalRoutingBroadcast();
    auto next = routing_table_->GetNextBroadcastSlice(kLocalAddress, 3);
    ASSERT_EQ(next.size(), 3u);
    EXPECT_NE(next.front().destination, skipped.front().destination);
}

TEST_F(RoutingTableRotationTest, GetNextBroadcastSlice_RotatesAndWraps) {
    SeedActiveRoutes(9);

    auto slice1 = SendSlice(kLocalAddress, /*max=*/3);
    auto slice2 = SendSlice(kLocalAddress, 3);
    auto slice3 = SendSlice(kLocalAddress, 3);
    auto slice4 = SendSlice(kLocalAddress, 3);

    EXPECT_EQ(slice1.size(), 3u);
    EXPECT_EQ(slice2.size(), 3u);
    EXPECT_EQ(slice3.size(), 3u);
    EXPECT_EQ(slice4.size(), 3u);

    std::set<AddressType> first_round;
    for (const auto& e : slice1)
        first_round.insert(e.destination);
    for (const auto& e : slice2)
        first_round.insert(e.destination);
    for (const auto& e : slice3)
        first_round.insert(e.destination);
    EXPECT_EQ(first_round.size(), 9u)
        << "First rotation must cover every active route exactly once";

    std::set<AddressType> first_slice_addrs;
    for (const auto& e : slice1)
        first_slice_addrs.insert(e.destination);
    std::set<AddressType> fourth_slice_addrs;
    for (const auto& e : slice4)
        fourth_slice_addrs.insert(e.destination);
    EXPECT_EQ(first_slice_addrs, fourth_slice_addrs)
        << "Cursor must wrap back to the start after exhausting the table";
}

TEST_F(RoutingTableRotationTest, GetNextBroadcastSlice_HandlesShrink) {
    SeedActiveRoutes(5);

    auto slice1 = SendSlice(kLocalAddress, /*max=*/3);
    EXPECT_EQ(slice1.size(), 3u);

    routing_table_->RemoveNode(0x2003);
    routing_table_->RemoveNode(0x2004);
    routing_table_->RemoveNode(0x2002);

    auto slice2 = SendSlice(kLocalAddress, 3);
    EXPECT_LE(slice2.size(), 2u)
        << "After shrinking to 2 entries, slice must be bounded by table size";

    auto slice3 = SendSlice(kLocalAddress, 3);
    EXPECT_FALSE(slice3.empty())
        << "Cursor must recover after the table shrinks below it";
}

TEST_F(RoutingTableRotationTest, GetNextBroadcastSlice_SingleSliceWhenSmall) {
    SeedActiveRoutes(4);

    auto slice1 = SendSlice(kLocalAddress,
                            /*max=*/24);
    EXPECT_EQ(slice1.size(), 4u);

    auto slice2 = SendSlice(kLocalAddress, 24);
    EXPECT_EQ(slice2.size(), 4u)
        << "When the table fits in one slice, subsequent calls return the "
           "same content (no churn)";

    std::set<AddressType> s1, s2;
    for (const auto& e : slice1)
        s1.insert(e.destination);
    for (const auto& e : slice2)
        s2.insert(e.destination);
    EXPECT_EQ(s1, s2);
}

TEST_F(RoutingTableRotationTest, GetNextBroadcastSlice_EmptyTableReturnsEmpty) {
    auto slice = SendSlice(kLocalAddress, 24);
    EXPECT_TRUE(slice.empty());
}

TEST_F(RoutingTableRotationTest, GetNextBroadcastSlice_ZeroMaxReturnsEmpty) {
    SeedActiveRoutes(4);
    auto slice = SendSlice(kLocalAddress,
                           /*max=*/0);
    EXPECT_TRUE(slice.empty());
}

TEST_F(RoutingTableRotationTest, GetNextBroadcastSlice_ExcludesAddress) {
    SeedActiveRoutes(3);
    constexpr AddressType kExclude = 0x2001;

    auto slice = SendSlice(kExclude, /*max=*/24);

    for (const auto& entry : slice) {
        EXPECT_NE(entry.destination, kExclude);
        EXPECT_NE(entry.destination, kLocalAddress);
    }
}

TEST_F(RoutingTableRotationTest, GetNextBroadcastSlice_ResetsOnClear) {
    SeedActiveRoutes(6);

    SendSlice(kLocalAddress, /*max=*/3);
    routing_table_->Clear();
    SeedActiveRoutes(6);

    auto slice = SendSlice(kLocalAddress, 3);
    EXPECT_EQ(slice.size(), 3u);
    EXPECT_EQ(slice.front().destination, 0x2000)
        << "Cursor must reset to 0 on Clear()";
}

TEST_F(RoutingTableRotationTest,
       GetNextBroadcastSlice_AlwaysIncludesCapabilityEntry) {
    SeedActiveRoutes(9);  // 9 normal routes
    AddGateway(0x3000);   // 1 capability-bearing route

    // With max=3 and one gateway, every slice reserves a slot for the gateway
    // and fills the remaining 2 from the rotating normal window. Five slices
    // cover all 9 normal routes (2 per slice).
    std::set<AddressType> normal_seen;
    for (int i = 0; i < 5; ++i) {
        auto slice = SendSlice(kLocalAddress, 3);
        ASSERT_FALSE(slice.empty());
        EXPECT_LE(slice.size(), 3u);

        bool has_gateway = false;
        std::set<AddressType> in_slice;
        for (const auto& e : slice) {
            EXPECT_TRUE(in_slice.insert(e.destination).second)
                << "No destination may appear twice in a single slice";
            if (e.destination == 0x3000) {
                has_gateway = true;
            } else {
                normal_seen.insert(e.destination);
            }
        }
        EXPECT_TRUE(has_gateway)
            << "Capability-bearing entry must appear in every slice (slice "
            << i << ")";
    }

    EXPECT_EQ(normal_seen.size(), 9u)
        << "Normal routes must still all be covered across a full rotation";
}

TEST_F(RoutingTableRotationTest,
       GetNextBroadcastSlice_PriorityDoesNotStarveNormal) {
    // More gateways than the per-slice priority reservation, plus a few normal
    // routes. The normal cursor must keep advancing every slice.
    for (int i = 0; i < 5; ++i)
        AddGateway(static_cast<AddressType>(0x3000 + i));
    SeedActiveRoutes(3, 0x2000);

    std::set<AddressType> normal_seen;
    for (int i = 0; i < 3; ++i) {
        auto slice = SendSlice(kLocalAddress, 3);
        ASSERT_FALSE(slice.empty());
        EXPECT_LE(slice.size(), 3u);
        std::set<AddressType> in_slice;
        for (const auto& e : slice) {
            EXPECT_TRUE(in_slice.insert(e.destination).second)
                << "No destination may appear twice in a single slice";
            if (e.destination >= 0x2000 && e.destination < 0x3000)
                normal_seen.insert(e.destination);
        }
    }

    EXPECT_EQ(normal_seen.size(), 3u)
        << "Normal routes must not be starved by priority entries";
}

TEST_F(RoutingTableRotationTest,
       GetNextBroadcastSlice_SingleEntryBudgetCoversEveryRoute) {
    AddGateway(0x3000);
    SeedActiveRoutes(3, 0x2000);

    // With room for one entry per slice, capability-bearing and normal routes
    // share one rotation: four slices cover the four routes.
    std::set<AddressType> seen;
    for (int i = 0; i < 4; ++i) {
        auto slice = SendSlice(kLocalAddress, 1);
        ASSERT_EQ(slice.size(), 1u);
        seen.insert(slice.front().destination);
    }

    EXPECT_TRUE(seen.count(0x3000))
        << "Capability-bearing route never broadcast with a budget of one";
    EXPECT_EQ(seen.size(), 4u)
        << "Every route must be broadcast once per rotation";
}

TEST_F(RoutingTableRotationTest, CapabilityEntriesTakeAtMostHalfOfASlice) {
    for (int i = 0; i < 6; ++i) {
        AddGateway(static_cast<AddressType>(0x3000 + i));
    }
    SeedActiveRoutes(12);

    for (size_t max_entries : {2u, 3u, 4u, 5u, 8u, 19u}) {
        const size_t half = std::max<size_t>(1, max_entries / 2);
        for (int i = 0; i < 12; ++i) {
            auto slice = SendSlice(kLocalAddress, max_entries);
            EXPECT_EQ(slice.size(), std::min<size_t>(max_entries, 18u));
            size_t gateways = 0;
            for (const auto& e : slice) {
                gateways += e.destination >= 0x3000 ? 1 : 0;
            }
            EXPECT_EQ(gateways, std::min<size_t>(6u, half))
                << "slice of " << max_entries << " entries";
        }
    }
}

TEST_F(RoutingTableRotationTest, ThreeGatewaysLeaveTwoPlacesOfThree) {
    for (int i = 0; i < 3; ++i) {
        AddGateway(static_cast<AddressType>(0x3000 + i));
    }
    SeedActiveRoutes(12);

    // Six slices of three carry the 12 normal routes, two at a time, and
    // each gateway twice.
    std::set<AddressType> normal_seen;
    std::map<AddressType, int> gateway_seen;
    for (int i = 0; i < 6; ++i) {
        for (const auto& e : SendSlice(kLocalAddress, 3)) {
            if (e.destination >= 0x3000) {
                gateway_seen[e.destination]++;
            } else {
                normal_seen.insert(e.destination);
            }
        }
    }
    EXPECT_EQ(normal_seen.size(), 12u);
    ASSERT_EQ(gateway_seen.size(), 3u);
    for (const auto& seen : gateway_seen) {
        EXPECT_EQ(seen.second, 2);
    }
}

TEST_F(RoutingTableRotationTest, PlacesNormalRoutesLeaveFreeGoToGateways) {
    for (int i = 0; i < 4; ++i) {
        AddGateway(static_cast<AddressType>(0x3000 + i));
    }
    SeedActiveRoutes(1);

    auto slice = SendSlice(kLocalAddress, 4);
    ASSERT_EQ(slice.size(), 4u);
    size_t gateways = 0;
    for (const auto& e : slice) {
        gateways += e.destination >= 0x3000 ? 1 : 0;
    }
    EXPECT_EQ(gateways, 3u);
}

}  // namespace test
}  // namespace loramesher
