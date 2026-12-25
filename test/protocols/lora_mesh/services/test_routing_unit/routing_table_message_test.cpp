/**
 * @file routing_table_message_test.cpp
 * @brief Characterisation tests for
 *        DistanceVectorRoutingTable::ProcessRoutingTableMessage
 *
 * Pins the observable effects of one received routing table message: the
 * return value, the route update callbacks and their order, the stored route
 * fields and the eviction choice. A differential test replays a fixed
 * pseudo-random stream of table operations and compares a digest of every
 * intermediate table state, callback, return value and log line.
 */

#include <gtest/gtest.h>

#include <cstring>
#include <memory>
#include <string>
#include <tuple>
#include <vector>

#include "protocols/lora_mesh/routing/distance_vector_routing_table.hpp"
#include "types/protocols/lora_mesh/network_node_route.hpp"
#include "utils/logger.hpp"

namespace loramesher {
namespace test {

using protocols::lora_mesh::DistanceVectorRoutingTable;
using types::protocols::lora_mesh::NetworkNodeRoute;
using types::protocols::lora_mesh::PathRtt;

namespace {

/**
 * @brief One route update callback invocation
 */
struct RouteEvent {
    bool added;
    AddressType destination;
    AddressType next_hop;
    uint8_t hop_count;

    bool operator==(const RouteEvent& other) const {
        return std::tie(added, destination, next_hop, hop_count) ==
               std::tie(other.added, other.destination, other.next_hop,
                        other.hop_count);
    }
};

std::ostream& operator<<(std::ostream& os, const RouteEvent& event) {
    return os << (event.added ? "+" : "-") << std::hex << "0x"
              << event.destination << " via 0x" << event.next_hop << std::dec
              << " hops " << static_cast<int>(event.hop_count);
}

}  // namespace

/**
 * @brief Fixture recording every route update callback
 */
class RoutingTableMessageTest : public ::testing::Test {
   protected:
    static constexpr AddressType kLocal = 0x1000;
    static constexpr AddressType kN1 = 0x1001;
    static constexpr AddressType kN2 = 0x1002;
    static constexpr AddressType kX = 0x2000;
    static constexpr AddressType kY = 0x2001;
    static constexpr AddressType kZ = 0x2002;
    static constexpr uint32_t kT = 1000000;
    static constexpr uint8_t kMaxHops = 10;
    static constexpr uint8_t kProvisional =
        NetworkNodeRoute::LinkQualityStats::kProvisionalQuality;

    void SetUp() override { UseTable(50); }

    void UseTable(size_t max_nodes) {
        table_ =
            std::make_unique<DistanceVectorRoutingTable>(kLocal, max_nodes);
        events_.clear();
        table_->SetRouteUpdateCallback([this](bool added, AddressType dest,
                                              AddressType next_hop,
                                              uint8_t hop_count) {
            events_.push_back({added, dest, next_hop, hop_count});
        });
    }

    static RoutingTableEntry Entry(AddressType dest, uint8_t hop_count,
                                   uint8_t link_quality = 200,
                                   uint8_t data_slots = 0,
                                   uint8_t capabilities = 0) {
        RoutingTableEntry entry(dest, hop_count, link_quality, data_slots,
                                capabilities);
        // A node names the destination itself as next hop of a direct route
        entry.next_hop = hop_count == 1 ? dest : 0;
        return entry;
    }

    bool Receive(AddressType source,
                 const std::vector<RoutingTableEntry>& entries, uint32_t time,
                 uint8_t source_capabilities = 0, uint8_t source_slots = 0) {
        return table_->ProcessRoutingTableMessage(source, entries, time, 200,
                                                  kMaxHops, source_capabilities,
                                                  source_slots);
    }

    NetworkNodeRoute Node(AddressType address) {
        auto node = table_->FindNode(address);
        EXPECT_TRUE(node.has_value()) << "node 0x" << std::hex << address;
        return node.value_or(NetworkNodeRoute{});
    }

    /**
     * @brief Callbacks fired since the previous call
     */
    std::vector<RouteEvent> TakeEvents() {
        std::vector<RouteEvent> taken;
        taken.swap(events_);
        return taken;
    }

    /**
     * @brief Store a route with chosen fields, replacing any existing one
     */
    void StoreRoute(AddressType dest, AddressType next_hop, uint8_t hop_count,
                    uint8_t quality, uint32_t time, bool is_manager = false) {
        NetworkNodeRoute node(dest, next_hop, hop_count, quality, time);
        node.is_network_manager = is_manager;
        ASSERT_TRUE(table_->AddNode(node));
    }

    std::unique_ptr<DistanceVectorRoutingTable> table_;
    std::vector<RouteEvent> events_;
};

using Events = std::vector<RouteEvent>;

// =============================================================================
// Source of the message
// =============================================================================

TEST_F(RoutingTableMessageTest, NewSourceIsStoredAsDirectNeighbour) {
    bool changed = table_->ProcessRoutingTableMessage(
        kN1, {}, kT, 200, kMaxHops, 0x03, 2, -80.0f, 7.5f, 1);

    EXPECT_TRUE(changed);
    EXPECT_EQ(TakeEvents(), (Events{{true, kN1, kN1, 1}}));

    auto node = Node(kN1);
    EXPECT_EQ(node.next_hop, kN1);
    EXPECT_EQ(node.routing_entry.hop_count, 1);
    EXPECT_EQ(node.routing_entry.link_quality, kProvisional);
    EXPECT_EQ(node.routing_entry.capabilities, 0x03);
    EXPECT_EQ(node.routing_entry.allocated_data_slots, 2);
    EXPECT_TRUE(node.is_active);
    EXPECT_FALSE(node.is_network_manager);
    EXPECT_EQ(node.last_seen, kT);
    EXPECT_EQ(node.last_updated, kT);
    EXPECT_EQ(node.link_stats.messages_received, 1u);
    EXPECT_EQ(node.link_stats.messages_expected, 1u);
    EXPECT_EQ(node.link_stats.remote_link_quality, 200);
    EXPECT_EQ(node.link_stats.last_message_time, kT);
    EXPECT_FLOAT_EQ(node.link_stats.last_rssi, -80.0f);
    EXPECT_FLOAT_EQ(node.link_stats.last_snr, 7.5f);
}

TEST_F(RoutingTableMessageTest, RepeatedMessageFromKnownSourceChangesNothing) {
    Receive(kN1, {}, kT, 0x03, 2);
    TakeEvents();

    EXPECT_FALSE(Receive(kN1, {}, kT + 1000, 0x03, 2));
    EXPECT_TRUE(TakeEvents().empty());

    auto node = Node(kN1);
    EXPECT_EQ(node.last_seen, kT + 1000);
    EXPECT_EQ(node.last_updated, kT);
    EXPECT_EQ(node.link_stats.messages_received, 2u);
    EXPECT_EQ(node.link_stats.last_message_time, kT + 1000);
    EXPECT_EQ(node.routing_entry.link_quality,
              node.link_stats.CalculateQuality());
}

TEST_F(RoutingTableMessageTest, SourceCapabilitiesAndSlotsFollowTheMessage) {
    Receive(kN1, {}, kT, 0x03, 2);
    TakeEvents();

    EXPECT_TRUE(Receive(kN1, {}, kT + 1, 0x01, 2));
    EXPECT_EQ(Node(kN1).routing_entry.capabilities, 0x01);

    EXPECT_TRUE(Receive(kN1, {}, kT + 2, 0x01, 5));
    EXPECT_EQ(Node(kN1).routing_entry.allocated_data_slots, 5);

    // A source reporting no capabilities clears the stored ones.
    EXPECT_TRUE(Receive(kN1, {}, kT + 3, 0x00, 5));
    EXPECT_EQ(Node(kN1).routing_entry.capabilities, 0x00);

    EXPECT_FALSE(Receive(kN1, {}, kT + 4, 0x00, 5));
    EXPECT_TRUE(TakeEvents().empty())
        << "capability and slot changes of the source fire no callback";
}

TEST_F(RoutingTableMessageTest, InactiveSourceIsReactivatedWithoutCallback) {
    Receive(kN1, {}, kT);
    table_->RemoveInactiveNodes(kT + 5000, 1000, 100000);
    EXPECT_EQ(TakeEvents(), (Events{{true, kN1, kN1, 1}, {false, kN1, 0, 0}}));
    ASSERT_FALSE(Node(kN1).is_active);

    EXPECT_TRUE(Receive(kN1, {}, kT + 5001));
    EXPECT_TRUE(TakeEvents().empty());

    auto node = Node(kN1);
    EXPECT_TRUE(node.is_active);
    EXPECT_EQ(node.link_stats.recovery_counter, 0);
    EXPECT_EQ(node.link_stats.inactive_probe_count, 0);
    EXPECT_EQ(node.last_seen, kT + 5001);
}

TEST_F(RoutingTableMessageTest, SourceWithUnusableRelayRouteBecomesDirect) {
    // kN2 is not in the table, so the relay route through it is unusable.
    ASSERT_TRUE(table_->UpdateRoute(kN2, kN1, 2, 200, 0, 0, kT));
    ASSERT_TRUE(table_->SetPathRtt(kN1, PathRtt{100, 10}));
    EXPECT_EQ(TakeEvents(), (Events{{true, kN1, kN2, 2}}));

    EXPECT_TRUE(Receive(kN1, {}, kT + 1));
    EXPECT_EQ(TakeEvents(), (Events{{true, kN1, kN1, 1}}));

    auto node = Node(kN1);
    EXPECT_EQ(node.next_hop, kN1);
    EXPECT_EQ(node.routing_entry.hop_count, 1);
    EXPECT_EQ(node.routing_entry.link_quality, kProvisional);
    EXPECT_EQ(node.path_rtt.srtt_ms, 0u);
    EXPECT_EQ(node.path_rtt.rttvar_ms, 0u);
    EXPECT_EQ(node.last_updated, kT);
}

TEST_F(RoutingTableMessageTest, EveryMessageCountsAsOneUpdate) {
    Receive(kN1, {Entry(kX, 1), Entry(kY, 1)}, kT);
    Receive(kN1, {}, kT + 1);
    Receive(kN2, {Entry(kZ, 1)}, kT + 2);

    EXPECT_NE(table_->GetStatistics().find("Updates: 3\n"), std::string::npos)
        << table_->GetStatistics();
}

// =============================================================================
// Advertised entries: new destinations
// =============================================================================

TEST_F(RoutingTableMessageTest, NewDestinationIsStoredThroughTheSource) {
    RoutingTableEntry entry(kX, 1, 200, 3, 0x02, 5);

    EXPECT_TRUE(Receive(kN1, {entry}, kT));
    EXPECT_EQ(TakeEvents(), (Events{{true, kN1, kN1, 1}, {true, kX, kN1, 2}}));

    auto node = Node(kX);
    EXPECT_EQ(node.next_hop, kN1);
    EXPECT_EQ(node.routing_entry.hop_count, 2);
    // Capped by the provisional quality of the link to the source.
    EXPECT_EQ(node.routing_entry.link_quality, kProvisional);
    EXPECT_EQ(node.routing_entry.allocated_data_slots, 3);
    EXPECT_EQ(node.routing_entry.capabilities, 0x02);
    EXPECT_EQ(node.routing_entry.control_slot_index, 5);
    EXPECT_EQ(node.control_slot_index, 0xFF);
    EXPECT_TRUE(node.is_active);
    EXPECT_FALSE(node.is_network_manager);
    EXPECT_EQ(node.last_seen, kT);
    EXPECT_EQ(node.last_updated, kT);
    EXPECT_EQ(node.link_stats.messages_received, 0u);
}

TEST_F(RoutingTableMessageTest, EntriesAreProcessedInMessageOrder) {
    EXPECT_TRUE(Receive(kN1, {Entry(kY, 2), Entry(kX, 1), Entry(kZ, 3)}, kT));
    EXPECT_EQ(TakeEvents(), (Events{{true, kN1, kN1, 1},
                                    {true, kY, kN1, 3},
                                    {true, kX, kN1, 2},
                                    {true, kZ, kN1, 4}}));

    auto nodes = table_->GetNodesCopy();
    ASSERT_EQ(nodes.size(), 4u);
    EXPECT_EQ(nodes[0].routing_entry.destination, kN1);
    EXPECT_EQ(nodes[1].routing_entry.destination, kY);
    EXPECT_EQ(nodes[2].routing_entry.destination, kX);
    EXPECT_EQ(nodes[3].routing_entry.destination, kZ);
}

TEST_F(RoutingTableMessageTest, UnusableEntriesAreSkipped) {
    Receive(kN1, {}, kT);
    TakeEvents();

    RoutingTableEntry through_us = Entry(kX, 1);
    through_us.next_hop = kLocal;

    std::vector<RoutingTableEntry> entries = {
        Entry(kLocal, 1),     // the local node
        Entry(0, 1),          // invalid address
        through_us,           // the sender routes through the local node
        Entry(kY, 255),       // hop count that cannot be incremented
        Entry(kZ, kMaxHops),  // one hop too far through the source
    };

    EXPECT_FALSE(Receive(kN1, entries, kT + 1));
    EXPECT_TRUE(TakeEvents().empty());
    EXPECT_EQ(table_->GetSize(), 1u);
}

TEST_F(RoutingTableMessageTest, LongestAcceptedPathEqualsMaxHops) {
    EXPECT_TRUE(Receive(kN1, {Entry(kX, kMaxHops - 1)}, kT));
    EXPECT_EQ(Node(kX).routing_entry.hop_count, kMaxHops);
}

TEST_F(RoutingTableMessageTest, RememberedCapabilitiesReturnWithANewRoute) {
    Receive(kN1, {Entry(kX, 1, 200, 0, 0x02)}, kT);
    ASSERT_TRUE(table_->RemoveNode(kX));
    TakeEvents();

    EXPECT_TRUE(Receive(kN1, {Entry(kX, 1, 200, 0, 0x00)}, kT + 1));
    EXPECT_EQ(Node(kX).routing_entry.capabilities, 0x02);
}

// =============================================================================
// Advertised entries: known destinations
// =============================================================================

TEST_F(RoutingTableMessageTest, SendersOwnEntryDoesNotReplaceItsDirectRoute) {
    Receive(kN1, {}, kT);
    TakeEvents();

    EXPECT_FALSE(
        Receive(kN1, {Entry(kN1, 0, 255), Entry(kN1, 1, 255)}, kT + 1));
    EXPECT_TRUE(TakeEvents().empty());

    auto node = Node(kN1);
    EXPECT_EQ(node.next_hop, kN1);
    EXPECT_EQ(node.routing_entry.hop_count, 1);
    EXPECT_EQ(table_->GetSize(), 1u);
}

TEST_F(RoutingTableMessageTest, BetterRouteReplacesStoredRouteWithOneCallback) {
    Receive(kN1, {Entry(kX, 2, 200, 1, 0x00)}, kT);
    Receive(kN2, {}, kT);
    ASSERT_TRUE(table_->SetPathRtt(kX, PathRtt{100, 10}));
    TakeEvents();

    EXPECT_TRUE(Receive(kN2, {Entry(kX, 1, 200, 4, 0x02)}, kT + 10));
    EXPECT_EQ(TakeEvents(), (Events{{true, kX, kN2, 2}}));

    auto node = Node(kX);
    EXPECT_EQ(node.next_hop, kN2);
    EXPECT_EQ(node.routing_entry.hop_count, 2);
    EXPECT_EQ(node.routing_entry.allocated_data_slots, 4);
    EXPECT_EQ(node.routing_entry.capabilities, 0x02);
    EXPECT_EQ(node.last_seen, kT + 10);
    EXPECT_EQ(node.last_updated, kT + 10);
    EXPECT_EQ(node.path_rtt.srtt_ms, 0u);
}

TEST_F(RoutingTableMessageTest, SameRouteFromItsNextHopOnlyRefreshesLastSeen) {
    Receive(kN1, {Entry(kX, 1, 200, 1, 0x00)}, kT);
    TakeEvents();

    EXPECT_FALSE(Receive(kN1, {Entry(kX, 1, 200, 1, 0x00)}, kT + 10));
    EXPECT_TRUE(TakeEvents().empty());

    auto node = Node(kX);
    EXPECT_EQ(node.last_seen, kT + 10);
    EXPECT_EQ(node.last_updated, kT);
}

TEST_F(RoutingTableMessageTest, WorseRouteFromAnotherNeighbourChangesNothing) {
    Receive(kN1, {Entry(kX, 1, 200, 1, 0x02)}, kT);
    Receive(kN2, {}, kT);
    TakeEvents();

    // Neither the data slots nor the known capabilities follow an
    // advertisement that does not replace the route.
    EXPECT_FALSE(Receive(kN2, {Entry(kX, 4, 200, 7, 0x04)}, kT + 10));
    EXPECT_TRUE(TakeEvents().empty());

    auto node = Node(kX);
    EXPECT_EQ(node.next_hop, kN1);
    EXPECT_EQ(node.routing_entry.hop_count, 2);
    EXPECT_EQ(node.routing_entry.allocated_data_slots, 1);
    EXPECT_EQ(node.routing_entry.capabilities, 0x02);
    EXPECT_EQ(node.last_updated, kT);
}

TEST_F(RoutingTableMessageTest, OverLongAdvertisementFromAnotherNeighbour) {
    Receive(kN1, {Entry(kX, 1)}, kT);
    Receive(kN2, {}, kT);
    TakeEvents();

    EXPECT_FALSE(Receive(kN2, {Entry(kX, kMaxHops)}, kT + 10));
    EXPECT_TRUE(TakeEvents().empty());

    auto node = Node(kX);
    EXPECT_TRUE(node.is_active);
    EXPECT_EQ(node.next_hop, kN1);
    EXPECT_EQ(node.routing_entry.hop_count, 2);
    EXPECT_EQ(node.last_seen, kT) << "a skipped entry refreshes nothing";
}

TEST_F(RoutingTableMessageTest, CapabilitiesSpreadWithoutRouteChange) {
    Receive(kN1, {Entry(kX, 1, 50, 0, 0x00)}, kT);
    Receive(kN2, {}, kT);
    TakeEvents();
    // The advertised qualities stay below the quality of either link, so the
    // stored route to kX keeps its cost while the links warm up.

    // Unknown capabilities are learned from any neighbour.
    EXPECT_TRUE(Receive(kN2, {Entry(kX, 4, 10, 0, 0x02)}, kT + 1));
    EXPECT_EQ(Node(kX).routing_entry.capabilities, 0x02);

    // Known capabilities change only on the word of the next hop.
    EXPECT_FALSE(Receive(kN2, {Entry(kX, 4, 10, 0, 0x04)}, kT + 2));
    EXPECT_EQ(Node(kX).routing_entry.capabilities, 0x02);

    EXPECT_TRUE(Receive(kN1, {Entry(kX, 1, 50, 0, 0x04)}, kT + 3));
    EXPECT_EQ(Node(kX).routing_entry.capabilities, 0x04);

    // An advertisement without capabilities never clears them.
    EXPECT_FALSE(Receive(kN1, {Entry(kX, 1, 50, 0, 0x00)}, kT + 4));
    EXPECT_EQ(Node(kX).routing_entry.capabilities, 0x04);

    EXPECT_TRUE(TakeEvents().empty())
        << "a capability change alone fires no callback";
    EXPECT_EQ(Node(kX).next_hop, kN1);
}

// =============================================================================
// Advertised entries: inactive destinations
// =============================================================================

TEST_F(RoutingTableMessageTest,
       InactiveRouteIgnoresLongerPathOfAnotherNeighbour) {
    Receive(kN1, {Entry(kX, 1)}, kT);
    Receive(kN1, {}, kT + 4500);
    Receive(kN2, {}, kT + 4500);
    table_->RemoveInactiveNodes(kT + 5000, 1000, 100000);
    EXPECT_EQ(TakeEvents(), (Events{{true, kN1, kN1, 1},
                                    {true, kX, kN1, 2},
                                    {true, kN2, kN2, 1},
                                    {false, kX, 0, 0}}));

    // Four hops through kN2, where this node has held two: the path of kN2
    // may run through this node, so it is not counted.
    for (uint32_t i = 1; i <= 3; i++) {
        EXPECT_FALSE(Receive(kN2, {Entry(kX, 3)}, kT + 5000 + i));
    }
    EXPECT_TRUE(TakeEvents().empty());
    auto kept = Node(kX);
    EXPECT_FALSE(kept.is_active);
    EXPECT_EQ(kept.next_hop, kN1);
    EXPECT_EQ(kept.routing_entry.hop_count, 2);
    EXPECT_EQ(kept.link_stats.recovery_counter, 0);
    EXPECT_EQ(kept.last_updated, kT);
}

TEST_F(RoutingTableMessageTest, InactiveRouteTakesLongerPathAfterTheHoldTime) {
    Receive(kN1, {Entry(kX, 1)}, kT);
    Receive(kN2, {}, kT + 4500);
    table_->RemoveInactiveNodes(kT + 5000, 1000, 100000);
    EXPECT_EQ(TakeEvents(), (Events{{true, kN1, kN1, 1},
                                    {true, kX, kN1, 2},
                                    {true, kN2, kN2, 1},
                                    {false, kN1, 0, 0},
                                    {false, kX, 0, 0}}));

    // The next hop is gone, and the other path is longer than any held
    EXPECT_FALSE(Receive(kN2, {Entry(kX, 3)}, kT + 5001));
    EXPECT_FALSE(Receive(kN2, {Entry(kX, 3)}, kT + 5002));
    EXPECT_TRUE(TakeEvents().empty());
    EXPECT_FALSE(Node(kX).is_active);

    // Four hops where this node has held two: one and a half route
    // timeouts without a route, however much longer the path is
    const uint32_t hold_ms = 1500;
    Receive(kN2, {}, kT + 5000 + hold_ms - 1);
    table_->RemoveInactiveNodes(kT + 5000 + hold_ms - 1, 1000, 100000);
    EXPECT_FALSE(Receive(kN2, {Entry(kX, 3)}, kT + 5000 + hold_ms - 1));
    EXPECT_FALSE(Receive(kN2, {Entry(kX, 3)}, kT + 5000 + hold_ms - 1));
    table_->RemoveInactiveNodes(kT + 5000 + hold_ms, 1000, 100000);
    TakeEvents();

    EXPECT_FALSE(Receive(kN2, {Entry(kX, 3)}, kT + 5001 + hold_ms));
    EXPECT_TRUE(Receive(kN2, {Entry(kX, 3)}, kT + 5002 + hold_ms));
    EXPECT_EQ(TakeEvents(), (Events{{true, kX, kN2, 4}}));

    auto moved = Node(kX);
    EXPECT_TRUE(moved.is_active);
    EXPECT_EQ(moved.next_hop, kN2);
    EXPECT_EQ(moved.routing_entry.hop_count, 4);
    EXPECT_EQ(moved.link_stats.recovery_counter, 0);
    EXPECT_EQ(moved.last_updated, kT + 5002 + hold_ms);
}

// A leaf behind a relay. The relay reached the destination directly for a
// moment, so the leaf has held two hops. The relay is back on its own path
// of three hops, and both neighbours of the leaf keep advertising the
// destination at four hops for the leaf.
TEST_F(RoutingTableMessageTest,
       NodeWithoutARouteTakesTheLongerPathAfterOneHoldTime) {
    Receive(kN1, {Entry(kX, 1)}, kT);
    Receive(kN2, {}, kT + 1);
    ASSERT_EQ(Node(kX).routing_entry.hop_count, 2);

    // The longer path of the next hop does not keep the route
    Receive(kN1, {Entry(kX, 3)}, kT + 600);
    Receive(kN2, {Entry(kX, 3)}, kT + 600);
    table_->RemoveInactiveNodes(kT + 1100, 1000, 100000);
    ASSERT_FALSE(Node(kX).is_active);

    // No route, and both neighbours offer one: refused during the hold
    for (uint32_t at = kT + 1200; at < kT + 1100 + 1500; at += 400) {
        EXPECT_FALSE(Receive(kN1, {Entry(kX, 3)}, at));
        EXPECT_FALSE(Receive(kN2, {Entry(kX, 3)}, at));
        table_->RemoveInactiveNodes(at, 1000, 100000);
        EXPECT_FALSE(Node(kX).is_active);
    }

    // One hold time after the route was lost the offer is taken, two hops
    // longer than any path held before
    table_->RemoveInactiveNodes(kT + 1100 + 1500, 1000, 100000);
    Receive(kN1, {Entry(kX, 3)}, kT + 2601);
    Receive(kN1, {Entry(kX, 3)}, kT + 2602);
    const auto taken = Node(kX);
    EXPECT_TRUE(taken.is_active);
    EXPECT_EQ(taken.next_hop, kN1);
    EXPECT_EQ(taken.routing_entry.hop_count, 4);
}

TEST_F(RoutingTableMessageTest, ChangeOfManagerEndsTheRoutesThroughTheOldOne) {
    table_->FollowManager(kN1);
    Receive(kN1, {Entry(kX, 1)}, kT);
    Receive(kN2, {Entry(kY, 1)}, kT + 1);
    TakeEvents();

    // Four hops through kN2 where this node holds two through kN1
    EXPECT_FALSE(Receive(kN2, {Entry(kX, 3)}, kT + 2));
    EXPECT_EQ(Node(kX).next_hop, kN1);

    table_->FollowManager(kN2);
    EXPECT_EQ(TakeEvents(), (Events{{false, kX, 0, 0}}));
    EXPECT_FALSE(Node(kX).is_active);
    EXPECT_TRUE(Node(kN1).is_active);
    EXPECT_TRUE(Node(kY).is_active);

    // The other path is taken without the wait for a longer path
    EXPECT_FALSE(Receive(kN2, {Entry(kX, 3)}, kT + 3));
    EXPECT_TRUE(Receive(kN2, {Entry(kX, 3)}, kT + 4));
    EXPECT_EQ(TakeEvents(), (Events{{true, kX, kN2, 4}}));

    // From here the four hops are the smallest hop count held
    EXPECT_FALSE(Receive(kN1, {Entry(kX, 4)}, kT + 5));
    EXPECT_EQ(Node(kX).next_hop, kN2);

    // The route that did not pass through the old manager keeps its hop
    // count: three hops where this node holds two
    EXPECT_FALSE(Receive(kN1, {Entry(kY, 2)}, kT + 6));
    EXPECT_EQ(Node(kY).next_hop, kN2);
}

TEST_F(RoutingTableMessageTest, InactiveRouteTakesAnyRouteThatIsNotLonger) {
    Receive(kN1, {Entry(kX, 2)}, kT);
    Receive(kN2, {}, kT + 4500);
    table_->RemoveInactiveNodes(kT + 5000, 1000, 100000);
    TakeEvents();

    // Same length and a much worse quality: accepted at once.
    EXPECT_TRUE(Receive(kN2, {Entry(kX, 2, 10)}, kT + 5001));
    EXPECT_EQ(TakeEvents(), (Events{{true, kX, kN2, 3}}));

    auto node = Node(kX);
    EXPECT_TRUE(node.is_active);
    EXPECT_EQ(node.next_hop, kN2);
    EXPECT_EQ(node.routing_entry.link_quality, 10);
    EXPECT_EQ(node.link_stats.recovery_counter, 0);
}

// =============================================================================
// Routes through the source
// =============================================================================

TEST_F(RoutingTableMessageTest, RoutesThroughSourceAreCappedToItsLinkQuality) {
    Receive(kN1, {}, kT);
    StoreRoute(kX, kN1, 2, 200, kT);
    StoreRoute(kY, kN2, 2, 200, kT);
    TakeEvents();

    EXPECT_TRUE(Receive(kN1, {}, kT + 1));
    EXPECT_TRUE(TakeEvents().empty());

    EXPECT_EQ(Node(kX).routing_entry.link_quality, kProvisional);
    EXPECT_EQ(Node(kY).routing_entry.link_quality, 200);
    EXPECT_EQ(Node(kX).last_seen, kT);

    EXPECT_FALSE(Receive(kN1, {}, kT + 2));
}

// =============================================================================
// Full table
// =============================================================================

TEST_F(RoutingTableMessageTest, NewDestinationEvictsTheLeastRecentlySeenNode) {
    UseTable(3);
    Receive(kN1, {Entry(kX, 1)}, kT);
    Receive(kN1, {Entry(kY, 1)}, kT + 100);
    ASSERT_EQ(table_->GetSize(), 3u);
    TakeEvents();

    EXPECT_TRUE(Receive(kN1, {Entry(kZ, 1)}, kT + 200));
    EXPECT_EQ(TakeEvents(), (Events{{false, kX, 0, 0}, {true, kZ, kN1, 2}}));

    EXPECT_EQ(table_->GetSize(), 3u);
    EXPECT_FALSE(table_->IsNodePresent(kX));
    EXPECT_TRUE(table_->IsNodePresent(kN1));
    EXPECT_TRUE(table_->IsNodePresent(kY));
    EXPECT_TRUE(table_->IsNodePresent(kZ));
}

TEST_F(RoutingTableMessageTest, NewSourceEvictsTheLeastRecentlySeenNode) {
    UseTable(2);
    Receive(kN1, {Entry(kX, 1)}, kT);
    Receive(kN1, {}, kT + 100);
    TakeEvents();

    EXPECT_TRUE(Receive(kN2, {}, kT + 200));
    EXPECT_EQ(TakeEvents(), (Events{{false, kX, 0, 0}, {true, kN2, kN2, 1}}));
    EXPECT_TRUE(table_->IsNodePresent(kN1));
    EXPECT_TRUE(table_->IsNodePresent(kN2));
}

TEST_F(RoutingTableMessageTest, DestinationIsDroppedWhenNothingCanBeEvicted) {
    UseTable(2);
    StoreRoute(kN1, kN1, 1, 200, kT, /*is_manager=*/true);
    StoreRoute(kY, kN2, 2, 100, kT, /*is_manager=*/true);

    EXPECT_FALSE(Receive(kN1, {Entry(kX, 1)}, kT + 1));
    EXPECT_TRUE(TakeEvents().empty());
    EXPECT_EQ(table_->GetSize(), 2u);
    EXPECT_FALSE(table_->IsNodePresent(kX));
}

TEST_F(RoutingTableMessageTest, MessageFromSourceThatCannotBeStored) {
    UseTable(2);
    StoreRoute(kY, kY, 1, 200, kT, /*is_manager=*/true);
    StoreRoute(kX, kN1, 2, 200, kT, /*is_manager=*/true);

    // The source stays unknown, its entries are ignored and routes through
    // it are capped to the quality assumed for an unknown node.
    EXPECT_TRUE(Receive(kN1, {Entry(kZ, 1)}, kT + 1));
    EXPECT_TRUE(TakeEvents().empty());
    EXPECT_EQ(table_->GetSize(), 2u);
    EXPECT_FALSE(table_->IsNodePresent(kN1));
    EXPECT_FALSE(table_->IsNodePresent(kZ));
    EXPECT_EQ(Node(kX).routing_entry.link_quality, 128);
    EXPECT_EQ(Node(kX).last_seen, kT);

    EXPECT_FALSE(Receive(kN1, {Entry(kZ, 1)}, kT + 2));
}

// =============================================================================
// Differential replay
// =============================================================================

namespace {

/**
 * @brief 64-bit FNV-1a accumulator
 */
class Digest {
   public:
    void Add(uint64_t value, int bytes) {
        for (int i = 0; i < bytes; ++i) {
            hash_ ^= static_cast<uint8_t>(value >> (8 * i));
            hash_ *= 1099511628211ull;
        }
    }

    void U8(uint8_t value) { Add(value, 1); }

    void U16(uint16_t value) { Add(value, 2); }

    void U32(uint32_t value) { Add(value, 4); }

    void U64(uint64_t value) { Add(value, 8); }

    void Float(float value) {
        uint32_t bits = 0;
        std::memcpy(&bits, &value, sizeof(bits));
        U32(bits);
    }

    void Text(const char* text) {
        for (; *text != '\0'; ++text) {
            U8(static_cast<uint8_t>(*text));
        }
        U8(0);
    }

    uint64_t Value() const { return hash_; }

   private:
    uint64_t hash_ = 1469598103934665603ull;
};

/**
 * @brief Deterministic generator, identical on every platform
 */
class Random {
   public:
    explicit Random(uint64_t seed) : state_(seed) {}

    uint32_t Next() {
        state_ ^= state_ >> 12;
        state_ ^= state_ << 25;
        state_ ^= state_ >> 27;
        return static_cast<uint32_t>((state_ * 2685821657736338717ull) >> 32);
    }

    uint32_t Below(uint32_t bound) { return Next() % bound; }

    bool Chance(uint32_t percent) { return Below(100) < percent; }

    template <typename T, size_t N>
    T Pick(const T (&values)[N]) {
        return values[Below(N)];
    }

   private:
    uint64_t state_;
};

/**
 * @brief Log handler digesting every line and counting selected ones
 */
class DigestLogHandler : public LogHandler {
   public:
    struct Counters {
        Digest digest;
        size_t lines = 0;
        size_t demoted = 0;
        size_t kept_relay = 0;
        size_t evicted = 0;
        size_t source_not_stored = 0;
        size_t source_rejected = 0;
        size_t capabilities_updated = 0;
        size_t capabilities_recalled = 0;
        size_t neighbour_added = 0;
        size_t route_added = 0;
    };

    explicit DigestLogHandler(Counters* counters) : counters_(counters) {}

    void Write(LogLevel level, const char* /*node_addr*/,
               const char* message) override {
        counters_->digest.U8(static_cast<uint8_t>(level));
        counters_->digest.Text(message);
        counters_->lines++;
        Count(message, "Demote 0x", &counters_->demoted);
        Count(message, "Kept relay route", &counters_->kept_relay);
        Count(message, "Removing oldest node", &counters_->evicted);
        Count(message, "Cannot add source node", &counters_->source_not_stored);
        Count(message, "not an active direct", &counters_->source_rejected);
        Count(message, "Updating capabilities for",
              &counters_->capabilities_updated);
        Count(message, "capabilities unknown",
              &counters_->capabilities_recalled);
        Count(message, "Added new direct neighbor",
              &counters_->neighbour_added);
        Count(message, "Added route to", &counters_->route_added);
    }

    void Flush() override {}

   private:
    static void Count(const char* message, const char* needle,
                      size_t* counter) {
        if (std::strstr(message, needle) != nullptr) {
            (*counter)++;
        }
    }

    Counters* counters_;
};

void AddNodeToDigest(Digest& digest, const NetworkNodeRoute& node) {
    const auto& entry = node.routing_entry;
    digest.U16(entry.destination);
    digest.U8(entry.hop_count);
    digest.U8(entry.link_quality);
    digest.U8(entry.allocated_data_slots);
    digest.U8(entry.capabilities);
    digest.U8(entry.control_slot_index);
    digest.U8(entry.reception_quality);
    digest.U16(entry.next_hop);

    digest.U32(node.last_seen);
    digest.U8(node.is_network_manager ? 1 : 0);
    digest.U16(node.next_hop);
    digest.U32(node.last_updated);
    digest.U8(node.is_active ? 1 : 0);
    digest.U8(node.control_slot_index);
    digest.U32(node.path_rtt.srtt_ms);
    digest.U32(node.path_rtt.rttvar_ms);

    const auto& stats = node.link_stats;
    digest.U32(stats.messages_expected);
    digest.U32(stats.messages_received);
    digest.U32(stats.last_message_time);
    digest.U8(stats.remote_link_quality);
    digest.U8(stats.remote_absent_streak);
    digest.U8(stats.local_broadcasts);
    digest.U8(stats.consecutive_missed);
    digest.U8(stats.ewma_quality);
    digest.U8(stats.recovery_counter);
    digest.U8(stats.inactive_probe_count);
    digest.U8(stats.ewma_alpha);
    digest.Float(stats.last_rssi);
    digest.Float(stats.last_snr);
    const auto window = stats.window.GetState();
    digest.U32(window.window);
    digest.U8(window.position);
    digest.U8(window.total_expected);
}

}  // namespace

/**
 * @brief Replays a fixed pseudo-random stream of table operations
 *
 * The state digest covers, after every operation, its return value, the
 * callbacks it fired and every field of every stored node in table order. The
 * log digest covers every log line in order. Both constants were recorded
 * from the implementation and change whenever the observable behaviour of
 * the routing table changes, on purpose or not. A deliberate change of
 * behaviour or log text updates them with the values the failure prints.
 */
class RoutingTableReplayTest : public ::testing::Test {
   protected:
    static constexpr AddressType kLocal = 0x1000;
    static constexpr size_t kOperations = 6000;

    void SetUp() override {
        previous_handler_ =
            LOG.SetHandler(std::make_unique<DigestLogHandler>(&log_));
        LOG.SetLogLevel(LogLevel::kDebug);
    }

    void TearDown() override { LOG.SetHandler(std::move(previous_handler_)); }

    void Replay(uint64_t seed, size_t max_nodes) {
        static constexpr AddressType kNeighbours[] = {0x1001, 0x1002, 0x1003,
                                                      0x1004, 0x1005, 0x1006};
        static constexpr AddressType kDestinations[] = {
            0x1001, 0x1002, 0x1003, 0x1004, 0x1005, 0x1006, 0x2000,
            0x2001, 0x2002, 0x2003, 0x2004, 0x2005, 0x2006, 0x2007,
            0x2000, 0x2001, 0x2002, 0x2003, kLocal, 0x0000};
        static constexpr AddressType kEntryNextHops[] = {
            0x0000, 0x0000, 0x1001, 0x1002, 0x1003, 0x2000, 0x2001, kLocal};
        static constexpr uint8_t kHopCounts[] = {0, 0,  1,  1, 1, 1,   2,   2,
                                                 2, 3,  3,  4, 5, 6,   8,   9,
                                                 9, 10, 11, 4, 3, 254, 255, 1};
        static constexpr uint8_t kQualities[] = {0,   1,   30,  64,  64,  100,
                                                 128, 128, 160, 200, 200, 220,
                                                 255, 255, 90,  180};
        static constexpr uint8_t kCapabilities[] = {0, 0, 0, 0, 1, 2, 3, 0};
        static constexpr uint8_t kMaxHopChoices[] = {10, 10, 10, 10, 5, 3};
        static constexpr size_t kMaxNodeChoices[] = {4, 6, 8, 8, 10, 12};

        Random random(seed);
        DistanceVectorRoutingTable table(kLocal, max_nodes);
        table.SetRouteUpdateCallback([this](bool added, AddressType dest,
                                            AddressType next_hop,
                                            uint8_t hop_count) {
            state_.U8(added ? 0xA1 : 0xA0);
            state_.U16(dest);
            state_.U16(next_hop);
            state_.U8(hop_count);
            callbacks_++;
        });

        uint32_t now = 1000000;
        for (size_t op = 0; op < kOperations; ++op) {
            now += random.Chance(3) ? 20000 + random.Below(60000)
                                    : random.Below(1500);
            uint32_t kind = random.Below(100);
            state_.U8(static_cast<uint8_t>(kind));

            if (kind < 60) {
                AddressType source = random.Chance(2)
                                         ? random.Pick(kDestinations)
                                         : random.Pick(kNeighbours);
                std::vector<RoutingTableEntry> entries;
                uint32_t count = random.Below(7);
                for (uint32_t i = 0; i < count; ++i) {
                    RoutingTableEntry entry(
                        random.Pick(kDestinations), random.Pick(kHopCounts),
                        random.Pick(kQualities),
                        static_cast<uint8_t>(random.Below(4)),
                        random.Pick(kCapabilities),
                        static_cast<uint8_t>(
                            random.Chance(50) ? 0xFF : random.Below(8)));
                    entry.reception_quality = random.Pick(kQualities);
                    entry.next_hop = random.Pick(kEntryNextHops);
                    entries.push_back(entry);
                }
                uint8_t local_quality =
                    random.Chance(25) ? 0 : random.Pick(kQualities);
                uint8_t max_hops = random.Pick(kMaxHopChoices);
                uint8_t source_caps = random.Pick(kCapabilities);
                uint8_t source_slots = static_cast<uint8_t>(random.Below(3));
                float rssi = -40.0f - static_cast<float>(random.Below(80));
                float snr = static_cast<float>(random.Below(40)) / 2.0f - 10.0f;
                uint8_t absent_threshold = random.Chance(50) ? 1 : 3;
                bool changed = table.ProcessRoutingTableMessage(
                    source, entries, now, local_quality, max_hops, source_caps,
                    source_slots, rssi, snr, absent_threshold);
                state_.U8(changed ? 1 : 0);
                messages_++;
                changed_messages_ += changed ? 1 : 0;
            } else if (kind < 70) {
                table.UpdateLinkStatistics();
            } else if (kind < 76) {
                table.NotifyLocalRoutingBroadcast();
            } else if (kind < 82) {
                state_.U32(static_cast<uint32_t>(
                    table.RemoveInactiveNodes(now, 20000, 60000)));
            } else if (kind < 88) {
                state_.U8(table.UpdateRoute(
                              random.Pick(kNeighbours),
                              random.Pick(kDestinations),
                              static_cast<uint8_t>(1 + random.Below(11)),
                              random.Pick(kQualities),
                              static_cast<uint8_t>(random.Below(4)),
                              random.Pick(kCapabilities), now)
                              ? 1
                              : 0);
            } else if (kind < 91) {
                state_.U8(table.UpdateNode(
                              random.Pick(kDestinations), random.Chance(40),
                              static_cast<uint8_t>(random.Below(3)),
                              random.Pick(kCapabilities), now)
                              ? 1
                              : 0);
            } else if (kind < 93) {
                NetworkNodeRoute node(random.Pick(kDestinations),
                                      random.Pick(kNeighbours),
                                      static_cast<uint8_t>(1 + random.Below(4)),
                                      random.Pick(kQualities), now);
                node.is_active = random.Chance(80);
                node.is_network_manager = random.Chance(30);
                state_.U8(table.AddNode(node) ? 1 : 0);
            } else if (kind < 95) {
                state_.U8(table.RemoveNode(random.Pick(kDestinations)) ? 1 : 0);
            } else if (kind < 96) {
                table.SetMaxNodes(random.Pick(kMaxNodeChoices));
            } else if (kind < 98) {
                table.DegradeRouteQuality(random.Pick(kDestinations),
                                          random.Pick(kQualities));
            } else if (kind < 99) {
                state_.U8(table.SetPathRtt(
                              random.Pick(kDestinations),
                              PathRtt{random.Below(5000), random.Below(500)})
                              ? 1
                              : 0);
            } else if (random.Chance(15)) {
                table.Clear();
            } else {
                table.SetLinkQualityParams(
                    static_cast<uint8_t>(40 + random.Below(100)),
                    static_cast<uint8_t>(3 + random.Below(10)),
                    static_cast<uint8_t>(1 + random.Below(3)));
            }

            auto nodes = table.GetNodesCopy();
            state_.U32(static_cast<uint32_t>(nodes.size()));
            for (const auto& node : nodes) {
                AddNodeToDigest(state_, node);
                inactive_seen_ += node.is_active ? 0 : 1;
            }
            state_.Text(table.GetStatistics().c_str());
        }
    }

    Digest state_;
    DigestLogHandler::Counters log_;
    size_t callbacks_ = 0;
    size_t messages_ = 0;
    size_t changed_messages_ = 0;
    size_t inactive_seen_ = 0;
    std::unique_ptr<LogHandler> previous_handler_;
};

TEST_F(RoutingTableReplayTest, RandomOperationStreamReproducesRecordedDigest) {
    Replay(0x9E3779B97F4A7C15ull, 8);
    Replay(0xD1B54A32D192ED03ull, 5);
    Replay(0x2545F4914F6CDD1Dull, 0);

    // The stream reaches the branches a digest could otherwise miss.
    EXPECT_GT(messages_, 10000u);
    EXPECT_GT(changed_messages_, 1000u);
    EXPECT_GT(callbacks_, 1000u);
    EXPECT_GT(inactive_seen_, 100u);
    EXPECT_GT(log_.demoted, 0u);
    EXPECT_GT(log_.kept_relay, 0u);
    EXPECT_GT(log_.evicted, 0u);
    EXPECT_GT(log_.source_not_stored, 0u);
    EXPECT_GT(log_.source_rejected, 0u);
    EXPECT_GT(log_.capabilities_updated, 0u);
    EXPECT_GT(log_.capabilities_recalled, 0u);
    EXPECT_GT(log_.neighbour_added, 0u);
    EXPECT_GT(log_.route_added, 0u);

    std::printf(
        "replay: messages=%zu changed=%zu callbacks=%zu inactive=%zu "
        "log_lines=%zu demoted=%zu kept_relay=%zu evicted=%zu "
        "source_not_stored=%zu source_rejected=%zu caps_updated=%zu "
        "caps_recalled=%zu neighbour_added=%zu route_added=%zu\n",
        messages_, changed_messages_, callbacks_, inactive_seen_, log_.lines,
        log_.demoted, log_.kept_relay, log_.evicted, log_.source_not_stored,
        log_.source_rejected, log_.capabilities_updated,
        log_.capabilities_recalled, log_.neighbour_added, log_.route_added);
    std::printf("replay: state digest 0x%016llX log digest 0x%016llX\n",
                static_cast<unsigned long long>(state_.Value()),
                static_cast<unsigned long long>(log_.digest.Value()));

    EXPECT_EQ(state_.Value(), 0x5CFF1C5581D2BFBFull);
    EXPECT_EQ(log_.digest.Value(), 0x2C7203E38938EEF1ull);
}

}  // namespace test
}  // namespace loramesher
