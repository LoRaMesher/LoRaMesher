/**
 * @file routing_table_sequence_test.cpp
 * @brief Unit tests for the sequence of a route and for refresh entries
 *
 * A routing frame carries the table version of its sender, and every entry
 * the sequence of its destination: the table version of the last frame of
 * the destination that the entry stands for. A route is refreshed only by a
 * sequence that is news. A refresh entry is a short entry that keeps a known
 * route alive.
 */

#include <gtest/gtest.h>

#include <map>
#include <string>

#include <algorithm>
#include <memory>
#include <optional>
#include <vector>

#include "protocols/lora_mesh/routing/distance_vector_routing_table.hpp"
#include "types/configurations/protocol_configuration.hpp"
#include "types/messages/loramesher/routing_table_entry.hpp"
#include "types/node_capabilities.hpp"
#include "types/protocols/lora_mesh/network_node_route.hpp"

namespace loramesher {
namespace test {

using protocols::lora_mesh::DistanceVectorRoutingTable;
using protocols::lora_mesh::IRoutingTable;

class RoutingTableSequenceTest : public ::testing::Test {
   protected:
    static constexpr AddressType kLocal = 0x1000;
    static constexpr AddressType kNeighborA = 0x1001;
    static constexpr AddressType kNeighborB = 0x1002;
    static constexpr AddressType kRemote = 0x2000;
    static constexpr uint32_t kStart = 1'000'000;
    static constexpr uint32_t kStepMs = 10'000;
    static constexpr uint32_t kRouteTimeoutMs = 180'000;
    static constexpr uint32_t kNodeTimeoutMs = 3'000'000;
    static constexpr uint8_t kMaxHops = 10;
    static constexpr uint8_t kQuality = 200;

    void SetUp() override {
        table_ = std::make_unique<DistanceVectorRoutingTable>(kLocal);
        // One feasible entry brings an inactive route back
        table_->SetLinkQualityParams(51, 3, 1);
    }

    static RoutingTableEntry Entry(AddressType destination, uint8_t hops,
                                   uint8_t sequence, AddressType next_hop = 0) {
        RoutingTableEntry entry;
        entry.destination = destination;
        entry.hop_count = hops;
        entry.link_quality = kQuality;
        entry.allocated_data_slots = 1;
        entry.next_hop = next_hop != 0 ? next_hop : destination;
        entry.sequence = sequence;
        return entry;
    }

    static RoutingRefreshEntry Refresh(AddressType destination, uint8_t hops,
                                       uint8_t sequence) {
        RoutingRefreshEntry entry;
        entry.destination = destination;
        entry.hop_count = hops;
        entry.sequence = sequence;
        return entry;
    }

    /// A frame of @p source with table version @p own_sequence
    bool Receive(AddressType source, uint8_t own_sequence,
                 const std::vector<RoutingTableEntry>& entries,
                 const std::vector<RoutingRefreshEntry>& refresh = {}) {
        now_ += kStepMs;
        return table_->ProcessRoutingTableMessage(
            source, entries, now_, kQuality, kMaxHops, 0, 1, 0.0F, 0.0F, 1,
            refresh, own_sequence);
    }

    types::protocols::lora_mesh::NetworkNodeRoute Node(AddressType address) {
        auto node = table_->FindNode(address);
        EXPECT_TRUE(node.has_value());
        return node.value_or(types::protocols::lora_mesh::NetworkNodeRoute{});
    }

    uint32_t LastSeen(AddressType address) { return Node(address).last_seen; }

    std::unique_ptr<DistanceVectorRoutingTable> table_;
    uint32_t now_ = kStart;
    uint8_t a_sequence_ = 0;
};

TEST_F(RoutingTableSequenceTest,
       DirectNeighbourHoldsTheTableVersionOfItsFrame) {
    Receive(kNeighborA, 41, {});
    EXPECT_TRUE(Node(kNeighborA).has_sequence);
    EXPECT_EQ(Node(kNeighborA).routing_entry.sequence, 41);
    Receive(kNeighborA, 42, {});
    EXPECT_EQ(Node(kNeighborA).routing_entry.sequence, 42);
    // The entry this node sends for the neighbour passes the sequence on
    const auto entries = table_->GetRoutingEntries(0);
    ASSERT_EQ(entries.size(), 1u);
    EXPECT_EQ(entries[0].sequence, 42);
}

/**
 * A node keeps every capability bit another node announces and passes the
 * byte on as it came, also the bits it has no meaning for. Bit 0x02 is
 * reserved for the bulk transfer of a later release.
 */
TEST_F(RoutingTableSequenceTest, CapabilityBitsOfOtherNodesAreCarriedOn) {
    const uint8_t announced =
        NodeCapabilities::GATEWAY | NodeCapabilities::BULK_TRANSFER | 0xA0;
    RoutingTableEntry entry = Entry(kRemote, 1, 5);
    entry.capabilities = announced;
    ASSERT_TRUE(Receive(kNeighborA, 1, {entry}));
    EXPECT_EQ(Node(kRemote).routing_entry.capabilities, announced);

    bool carried = false;
    for (const RoutingTableEntry& sent : table_->GetRoutingEntries(0)) {
        if (sent.destination == kRemote) {
            carried = true;
            EXPECT_EQ(sent.capabilities, announced);
        }
    }
    EXPECT_TRUE(carried);

    // The byte survives the frame as well
    const auto frame = table_->GetNextBroadcastFrame(kLocal, 4, 44);
    bool in_frame = false;
    for (const RoutingTableEntry& sent : frame.entries) {
        if (sent.destination == kRemote) {
            in_frame = true;
            EXPECT_EQ(sent.capabilities, announced);
        }
    }
    EXPECT_TRUE(in_frame);
}

TEST(NodeCapabilitiesTest, ANodeOfThisReleaseNeverAnnouncesBulkTransfer) {
    EXPECT_EQ(NodeCapabilities::BULK_TRANSFER, 0x02);
    LoRaMeshProtocolConfig config(0x1000);
    EXPECT_EQ(config.getNodeCapabilities() & NodeCapabilities::BULK_TRANSFER,
              0);
    config.setNodeCapabilities(NodeCapabilities::GATEWAY |
                               NodeCapabilities::BULK_TRANSFER);
    EXPECT_EQ(config.getNodeCapabilities(), NodeCapabilities::GATEWAY);
}

TEST_F(RoutingTableSequenceTest, EntryWithANewSequenceRefreshesTheRoute) {
    Receive(kNeighborA, 1, {Entry(kRemote, 1, 10)});
    ASSERT_EQ(table_->FindNextHop(kRemote), kNeighborA);
    EXPECT_EQ(Node(kRemote).routing_entry.sequence, 10);
    for (uint8_t i = 1; i <= 5; ++i) {
        Receive(kNeighborA, static_cast<uint8_t>(1 + i),
                {Entry(kRemote, 1, static_cast<uint8_t>(10 + i))});
        EXPECT_EQ(LastSeen(kRemote), now_) << "entry " << int(i);
    }
    EXPECT_EQ(Node(kRemote).routing_entry.sequence, 15);
}

/**
 * The next hop repeats what it holds when it hears nothing new. One repeat
 * refreshes the route, later ones do not, and the route times out although
 * its next hop keeps advertising it.
 */
TEST_F(RoutingTableSequenceTest, RepeatedSequenceRefreshesOnce) {
    Receive(kNeighborA, 1, {Entry(kRemote, 1, 10)});
    Receive(kNeighborA, 2, {Entry(kRemote, 1, 10)});
    const uint32_t refreshed = now_;
    EXPECT_EQ(LastSeen(kRemote), refreshed);
    for (uint8_t i = 0; i < 30; ++i) {
        Receive(kNeighborA, static_cast<uint8_t>(3 + i),
                {Entry(kRemote, 1, 10)});
        EXPECT_EQ(LastSeen(kRemote), refreshed) << "repeat " << int(i);
        table_->RemoveInactiveNodes(now_, kRouteTimeoutMs, kNodeTimeoutMs);
    }
    EXPECT_FALSE(Node(kRemote).is_active);
    EXPECT_TRUE(Node(kNeighborA).is_active);

    // The same news does not bring the route back
    Receive(kNeighborA, 40, {Entry(kRemote, 1, 10)});
    EXPECT_FALSE(Node(kRemote).is_active);
    // News does
    Receive(kNeighborA, 41, {Entry(kRemote, 1, 11)});
    EXPECT_TRUE(Node(kRemote).is_active);
    EXPECT_EQ(LastSeen(kRemote), now_);
}

/**
 * A destination that starts again counts from another value. The next hop
 * passes it on, and any value other than the stored one is news from it.
 */
TEST_F(RoutingTableSequenceTest, LowerSequenceFromTheNextHopIsNews) {
    Receive(kNeighborA, 1, {Entry(kRemote, 1, 200)});
    Receive(kNeighborA, 2, {Entry(kRemote, 1, 3)});
    EXPECT_EQ(LastSeen(kRemote), now_);
    EXPECT_EQ(Node(kRemote).routing_entry.sequence, 3);
}

/**
 * After the destination left, a neighbour that learned the route from this
 * node still advertises it, with a sequence that is not ahead. It neither
 * brings the route back nor takes it over.
 */
TEST_F(RoutingTableSequenceTest, OldNewsFromAnotherNeighbourIsNotUsed) {
    Receive(kNeighborB, 1, {});
    Receive(kNeighborA, 1, {Entry(kRemote, 1, 10)});
    for (uint8_t i = 0; i < 30; ++i) {
        Receive(kNeighborA, static_cast<uint8_t>(2 + i), {});
        Receive(kNeighborB, static_cast<uint8_t>(2 + i),
                {Entry(kRemote, 3, 9, 0x3000)});
        table_->RemoveInactiveNodes(now_, kRouteTimeoutMs, kNodeTimeoutMs);
    }
    ASSERT_FALSE(Node(kRemote).is_active);

    Receive(kNeighborB, 40, {Entry(kRemote, 3, 10, 0x3000)});
    EXPECT_FALSE(Node(kRemote).is_active) << "the same sequence came back";
    Receive(kNeighborB, 41, {Entry(kRemote, 3, 7, 0x3000)});
    EXPECT_FALSE(Node(kRemote).is_active) << "an older sequence came back";

    // A neighbour that has heard the destination since holds a newer one
    Receive(kNeighborB, 42, {Entry(kRemote, 1, 12)});
    EXPECT_TRUE(Node(kRemote).is_active);
    EXPECT_EQ(table_->FindNextHop(kRemote), kNeighborB);
    EXPECT_EQ(Node(kRemote).routing_entry.sequence, 12);
}

// A longer path brings older news of a destination. A route in use moves
// to a better path all the same, but the move does not make it younger:
// it is refreshed again when that path brings a sequence of its own.
TEST_F(RoutingTableSequenceTest, MoveToAPathWithOlderNewsDoesNotRefresh) {
    Receive(kNeighborB, 1, {});
    Receive(kNeighborA, 1, {Entry(kRemote, 2, 50, 0x3000)});
    ASSERT_EQ(table_->FindNextHop(kRemote), kNeighborA);
    const uint32_t seen_with_a = LastSeen(kRemote);

    // Shorter, and its sequence is behind the stored one
    Receive(kNeighborB, 2, {Entry(kRemote, 1, 44)});
    EXPECT_EQ(table_->FindNextHop(kRemote), kNeighborB);
    EXPECT_EQ(Node(kRemote).routing_entry.sequence, 44);
    EXPECT_EQ(LastSeen(kRemote), seen_with_a);

    // The next sequence of the new path refreshes the route
    Receive(kNeighborB, 3, {Entry(kRemote, 1, 45)});
    EXPECT_EQ(LastSeen(kRemote), now_);
}

// An entry of another neighbour with older news that is no better than the
// route in use changes nothing
TEST_F(RoutingTableSequenceTest, OlderNewsOfAWorsePathIsIgnored) {
    Receive(kNeighborB, 1, {});
    Receive(kNeighborA, 1, {Entry(kRemote, 1, 50)});
    ASSERT_EQ(table_->FindNextHop(kRemote), kNeighborA);
    const uint32_t seen_with_a = LastSeen(kRemote);

    Receive(kNeighborB, 2, {Entry(kRemote, 3, 44, 0x3000)});
    EXPECT_EQ(table_->FindNextHop(kRemote), kNeighborA);
    EXPECT_EQ(Node(kRemote).routing_entry.sequence, 50);
    EXPECT_EQ(LastSeen(kRemote), seen_with_a);
}

/**
 * A frame built without a sequence (kNoSourceSequence) refreshes as before.
 */
TEST_F(RoutingTableSequenceTest, FrameWithoutSequenceRefreshesEveryTime) {
    for (int i = 0; i < 5; ++i) {
        now_ += kStepMs;
        table_->ProcessRoutingTableMessage(
            kNeighborA, std::vector<RoutingTableEntry>{Entry(kRemote, 1, 0)},
            now_, kQuality, kMaxHops);
        EXPECT_EQ(LastSeen(kRemote), now_);
    }
    EXPECT_FALSE(Node(kRemote).has_sequence);
}

// ---------------------------------------------------------------------------
// Refresh entries on reception
// ---------------------------------------------------------------------------

TEST_F(RoutingTableSequenceTest, RefreshEntryKeepsAKnownRouteAlive) {
    RoutingTableEntry full = Entry(kRemote, 2, 10, 0x3000);
    full.allocated_data_slots = 4;
    full.capabilities = 0x02;
    Receive(kNeighborA, 1, {full});
    ASSERT_EQ(table_->FindNextHop(kRemote), kNeighborA);

    Receive(kNeighborA, 2, {}, {Refresh(kRemote, 2, 11)});
    EXPECT_EQ(LastSeen(kRemote), now_);
    const auto node = Node(kRemote);
    EXPECT_EQ(node.routing_entry.sequence, 11);
    EXPECT_EQ(node.routing_entry.hop_count, 3);
    EXPECT_EQ(node.routing_entry.allocated_data_slots, 4);
    EXPECT_EQ(node.routing_entry.capabilities, 0x02);
}

TEST_F(RoutingTableSequenceTest, RefreshEntryFollowsTheSequenceRule) {
    Receive(kNeighborA, 1, {Entry(kRemote, 1, 10)});
    Receive(kNeighborA, 2, {}, {Refresh(kRemote, 1, 10)});
    const uint32_t refreshed = now_;
    EXPECT_EQ(LastSeen(kRemote), refreshed);
    Receive(kNeighborA, 3, {}, {Refresh(kRemote, 1, 10)});
    EXPECT_EQ(LastSeen(kRemote), refreshed);
}

TEST_F(RoutingTableSequenceTest, RefreshEntryCarriesANewHopCount) {
    Receive(kNeighborA, 1, {Entry(kRemote, 2, 10, 0x3000)});
    ASSERT_EQ(Node(kRemote).routing_entry.hop_count, 3);
    // The next hop found a shorter path
    Receive(kNeighborA, 2, {}, {Refresh(kRemote, 1, 11)});
    EXPECT_EQ(Node(kRemote).routing_entry.hop_count, 2);
    EXPECT_EQ(LastSeen(kRemote), now_);
}

TEST_F(RoutingTableSequenceTest, RefreshEntryForAnUnknownDestinationIsIgnored) {
    Receive(kNeighborA, 1, {});
    Receive(kNeighborA, 2, {}, {Refresh(kRemote, 1, 10)});
    EXPECT_FALSE(table_->FindNode(kRemote).has_value());
}

TEST_F(RoutingTableSequenceTest, RefreshEntryOfAnotherNeighbourIsIgnored) {
    Receive(kNeighborB, 1, {});
    Receive(kNeighborA, 1, {Entry(kRemote, 2, 10, 0x3000)});
    const uint32_t seen = LastSeen(kRemote);
    // Shorter and newer, but the fields it leaves out are those of the
    // route through A
    Receive(kNeighborB, 2, {}, {Refresh(kRemote, 1, 20)});
    EXPECT_EQ(table_->FindNextHop(kRemote), kNeighborA);
    EXPECT_EQ(LastSeen(kRemote), seen);
    EXPECT_EQ(Node(kRemote).routing_entry.sequence, 10);
}

/**
 * A neighbour that names this node in a refresh entry still lists it: the
 * reception quality of its last full entry stays.
 */
TEST_F(RoutingTableSequenceTest, RefreshEntryForThisNodeKeepsTheLinkBothWays) {
    const auto frame = [this](uint8_t sequence, uint8_t reported,
                              const std::vector<RoutingRefreshEntry>& refresh) {
        now_ += kStepMs;
        table_->NotifyLocalRoutingBroadcast();
        table_->ProcessRoutingTableMessage(kNeighborA, {}, now_, reported,
                                           kMaxHops, 0, 1, 0.0F, 0.0F, 1,
                                           refresh, sequence);
    };
    for (uint8_t i = 0; i < 6; ++i) {
        frame(i, 180, {});
    }
    const uint8_t remote = Node(kNeighborA).link_stats.remote_link_quality;
    ASSERT_GT(remote, 0);

    for (uint8_t i = 6; i < 12; ++i) {
        frame(i, 0, {Refresh(kLocal, 1, 7)});
    }
    EXPECT_EQ(Node(kNeighborA).link_stats.remote_link_quality, remote);
    EXPECT_EQ(Node(kNeighborA).link_stats.remote_absent_streak, 0);

    // Left out of the frame altogether, the node is no longer listed
    for (uint8_t i = 12; i < 18; ++i) {
        frame(i, 0, {});
    }
    EXPECT_EQ(Node(kNeighborA).link_stats.remote_link_quality, 0);
}

// ---------------------------------------------------------------------------
// What a node sends
// ---------------------------------------------------------------------------

class RoutingFrameContentTest : public RoutingTableSequenceTest {
   protected:
    static constexpr size_t kFullSize = 11;
    static constexpr size_t kRefreshSize = 4;

    /// Neighbour A advertises @p count destinations, all with news
    void LearnDestinations(int count) {
        std::vector<RoutingTableEntry> entries;
        for (int i = 0; i < count; ++i) {
            entries.push_back(Entry(static_cast<AddressType>(kRemote + i), 1,
                                    static_cast<uint8_t>(round_)));
        }
        Receive(kNeighborA, static_cast<uint8_t>(round_), entries);
        ++round_;
    }

    /// Rounds that let the measured link quality of A settle
    void Settle(int count) {
        for (int i = 0; i < 12; ++i) {
            LearnDestinations(count);
        }
    }

    IRoutingTable::BroadcastFrame SendFrame(size_t max_entries,
                                            size_t entry_bytes) {
        auto frame =
            table_->GetNextBroadcastFrame(kLocal, max_entries, entry_bytes);
        EXPECT_LE(frame.entries.size() * kFullSize +
                      frame.refresh.size() * kRefreshSize,
                  entry_bytes);
        table_->NotifyLocalRoutingBroadcast();
        return frame;
    }

    int round_ = 1;
};

TEST_F(RoutingFrameContentTest, DestinationGoesInFullTheFirstTime) {
    Settle(2);  // table: A and two destinations
    const auto frame = SendFrame(3, 36);
    EXPECT_EQ(frame.entries.size(), 3u);
    EXPECT_EQ(frame.refresh.size(), 0u);
}

/**
 * With room for 3 full entries (36 bytes) and a table of 9 unchanged
 * destinations, a frame of refresh entries names all 9.
 */
TEST_F(RoutingFrameContentTest, UnchangedDestinationsGoAsRefreshEntries) {
    Settle(8);  // A and 8 destinations
    // Three frames send every destination in full once
    for (int i = 0; i < 3; ++i) {
        const auto frame = SendFrame(3, 36);
        EXPECT_EQ(frame.entries.size(), 3u) << "frame " << i;
        EXPECT_EQ(frame.refresh.size(), 0u) << "frame " << i;
    }
    LearnDestinations(8);
    const auto frame = SendFrame(3, 36);
    EXPECT_EQ(frame.entries.size(), 0u);
    ASSERT_EQ(frame.refresh.size(), 9u);
    for (const auto& refresh : frame.refresh) {
        const auto node = Node(refresh.destination);
        EXPECT_EQ(refresh.sequence, node.routing_entry.sequence);
        EXPECT_EQ(refresh.hop_count, node.routing_entry.hop_count);
    }
}

/**
 * A destination goes as a refresh entry kRefreshEntriesPerFullEntry times
 * in a row and then in full again, so a neighbour that missed the full
 * entry gets the next one.
 */
TEST_F(RoutingFrameContentTest, EveryFourthEntryOfADestinationIsFull) {
    Settle(8);  // A and 8 destinations: 9 refresh entries fill a frame
    std::string seen;
    for (int i = 0; i < 12; ++i) {
        LearnDestinations(8);
        const auto frame = SendFrame(3, 36);
        if (std::any_of(frame.entries.begin(), frame.entries.end(),
                        [](const RoutingTableEntry& entry) {
                            return entry.destination == kRemote;
                        })) {
            seen += 'F';
        } else if (std::any_of(frame.refresh.begin(), frame.refresh.end(),
                               [](const RoutingRefreshEntry& entry) {
                                   return entry.destination == kRemote;
                               })) {
            seen += 'R';
        }
    }
    EXPECT_EQ(seen.substr(0, 5), "FRRRF") << seen;
}

TEST_F(RoutingFrameContentTest, ChangedFieldSendsTheDestinationInFull) {
    Settle(8);
    for (int i = 0; i < 3; ++i) {
        SendFrame(3, 36);
    }
    LearnDestinations(8);
    ASSERT_EQ(SendFrame(3, 36).refresh.size(), 9u);

    ASSERT_TRUE(table_->SetControlSlotIndex(kRemote, 5));
    bool sent = false;
    for (int i = 0; i < 4 && !sent; ++i) {
        LearnDestinations(8);
        const auto frame = SendFrame(3, 36);
        for (const auto& refresh : frame.refresh) {
            EXPECT_NE(refresh.destination, kRemote);
        }
        for (const auto& entry : frame.entries) {
            if (entry.destination == kRemote) {
                EXPECT_EQ(entry.control_slot_index, 5);
                sent = true;
            }
        }
    }
    EXPECT_TRUE(sent);
}

/**
 * Bytes that carry no further destination turn refresh entries back into
 * full ones: a table that fits a frame in full is always sent in full.
 */
TEST_F(RoutingFrameContentTest, TableThatFitsInFullIsSentInFull) {
    Settle(2);  // A and two destinations: 33 bytes in full
    for (int i = 0; i < 6; ++i) {
        LearnDestinations(2);
        const auto frame = SendFrame(3, 36);
        EXPECT_EQ(frame.entries.size(), 3u) << "frame " << i;
        EXPECT_EQ(frame.refresh.size(), 0u) << "frame " << i;
    }
}

/**
 * Four destinations in 36 bytes: all four fit with two of them in full,
 * and the two in full are the ones whose full entry is oldest.
 */
TEST_F(RoutingFrameContentTest, LeftOverBytesUpgradeTheOldestFullEntries) {
    Settle(3);  // A and three destinations
    for (int i = 0; i < 2; ++i) {
        SendFrame(3, 36);
    }
    std::map<AddressType, int> full_count;
    for (int i = 0; i < 8; ++i) {
        LearnDestinations(3);
        const auto frame = SendFrame(3, 36);
        EXPECT_EQ(frame.entries.size() + frame.refresh.size(), 4u);
        EXPECT_GE(frame.entries.size(), 2u) << "frame " << i;
        for (const auto& entry : frame.entries) {
            full_count[entry.destination]++;
        }
    }
    // Every destination had its share of the full entries
    ASSERT_EQ(full_count.size(), 4u);
    for (const auto& [destination, count] : full_count) {
        EXPECT_GE(count, 3) << "destination " << destination;
    }
}

/**
 * What a frame said is taken over only when it was sent: a frame that was
 * built and dropped leaves the destinations due in full.
 */
TEST_F(RoutingFrameContentTest, FrameThatWasNotSentIsBuiltAgain) {
    Settle(2);
    const auto dropped = table_->GetNextBroadcastFrame(kLocal, 3, 36);
    EXPECT_EQ(dropped.entries.size(), 3u);
    const auto again = SendFrame(3, 36);
    ASSERT_EQ(again.entries.size(), 3u);
    for (size_t i = 0; i < 3; ++i) {
        EXPECT_EQ(again.entries[i].destination, dropped.entries[i].destination);
    }
}

/**
 * The count based slice is unchanged: full entries only, as many as asked.
 */
TEST_F(RoutingFrameContentTest, SliceByCountStaysFull) {
    Settle(8);
    SendFrame(3, 36);
    const auto slice = table_->GetNextBroadcastSlice(kLocal, 3);
    EXPECT_EQ(slice.size(), 3u);
}

}  // namespace test
}  // namespace loramesher
