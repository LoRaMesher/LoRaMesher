/**
 * @file routing_table_withdrawal_test.cpp
 * @brief Unit tests for the withdrawal of routes to a node that left
 *
 * Drives several DistanceVectorRoutingTable instances with a controlled
 * clock, exchanging their routing broadcasts over a given set of links the
 * way NetworkService does once per superframe, and checks what remains of
 * the routes to a node after it stops transmitting.
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdio>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "protocols/lora_mesh/routing/distance_vector_routing_table.hpp"
#include "types/protocols/lora_mesh/network_node_route.hpp"

namespace loramesher {
namespace test {

using protocols::lora_mesh::DistanceVectorRoutingTable;
using types::protocols::lora_mesh::NetworkNodeRoute;

namespace {

/**
 * @brief A set of routing tables that exchange broadcasts over fixed links
 *
 * One superframe runs, for every live node, the link statistics update and
 * the periodic cleanup, then one routing broadcast per node in address
 * order, delivered to every live node that hears the sender. Each node has
 * its own cleanup timer, as each NetworkService has.
 */
class RoutingMesh {
   public:
    static constexpr uint32_t kSlotMs = 100;
    static constexpr uint32_t kCleanupIntervalMs = 60'000;
    static constexpr uint32_t kRouteTimeoutMs = 180'000;
    static constexpr uint32_t kNodeTimeoutMs = 300'000;
    static constexpr uint32_t kSuperframeMs = 10'000;
    static constexpr uint8_t kMaxHops = 10;
    static constexpr size_t kSliceCapacity = 32;

    /// Decides whether `to` receives the broadcast of `from` in a superframe
    using Hears =
        std::function<bool(AddressType from, AddressType to, size_t frame)>;

    /**
     * @brief Add a node
     *
     * @param address Node address
     * @param cleanup_phase_ms Delay before the node's first periodic cleanup
     */
    void AddNode(AddressType address, uint32_t cleanup_phase_ms = 0) {
        Node node;
        node.table = std::make_unique<DistanceVectorRoutingTable>(address);
        node.table->SetMaxHops(kMaxHops);
        node.next_cleanup_ms = now_ms_ + cleanup_phase_ms;
        nodes_.emplace(address, std::move(node));
    }

    void SetHears(Hears hears) { hears_ = std::move(hears); }

    void SwitchOff(AddressType address) { nodes_.at(address).alive = false; }

    DistanceVectorRoutingTable& Table(AddressType address) {
        return *nodes_.at(address).table;
    }

    void RunSuperframes(size_t count) {
        for (size_t i = 0; i < count; ++i) {
            RunSuperframe();
        }
    }

    /// Follow next hops from `from` towards `destination`
    std::vector<AddressType> Walk(AddressType from, AddressType destination,
                                  size_t max_steps) {
        std::vector<AddressType> path;
        AddressType at = from;
        for (size_t i = 0; i < max_steps && at != destination; ++i) {
            auto it = nodes_.find(at);
            if (it == nodes_.end() || !it->second.alive) {
                break;
            }
            at = it->second.table->FindNextHop(destination);
            if (at == 0) {
                break;
            }
            path.push_back(at);
        }
        return path;
    }

    /// Whether any live node holds an entry, active or not, for `destination`
    bool AnyEntryFor(AddressType destination) {
        for (auto& [address, node] : nodes_) {
            if (node.alive && node.table->IsNodePresent(destination)) {
                return true;
            }
        }
        return false;
    }

    /// Whether the next hops of the live nodes towards `destination` lead
    /// back to a node already passed
    bool HasRing(AddressType destination) {
        for (auto& [start, node] : nodes_) {
            if (!node.alive || start == destination) {
                continue;
            }
            std::vector<AddressType> walk{start};
            for (AddressType next : Walk(start, destination, nodes_.size())) {
                if (std::find(walk.begin(), walk.end(), next) != walk.end()) {
                    return true;
                }
                walk.push_back(next);
            }
        }
        return false;
    }

    /// Largest hop count of an active route to `destination`
    int HighestHopCount(AddressType destination) {
        int highest = 0;
        for (auto& [address, node] : nodes_) {
            auto route = node.table->FindNode(destination);
            if (node.alive && route.has_value() && route->is_active) {
                highest =
                    std::max<int>(highest, route->routing_entry.hop_count);
            }
        }
        return highest;
    }

    size_t Frame() const { return frame_; }

    /**
     * @brief Run superframes, checking after each one that no live node has
     *        an active route to `destination`
     *
     * @return Number of superframes after which some node had such a route
     */
    size_t CountSuperframesWithRouteTo(AddressType destination, size_t count) {
        size_t with_route = 0;
        for (size_t i = 0; i < count; ++i) {
            RunSuperframe();
            for (auto& [address, node] : nodes_) {
                if (node.alive && node.table->FindNextHop(destination) != 0) {
                    ++with_route;
                    break;
                }
            }
        }
        return with_route;
    }

    /// Route of every live node towards `destination`, for failure messages
    std::string Describe(AddressType destination) {
        std::string out;
        for (auto& [address, node] : nodes_) {
            if (!node.alive) {
                continue;
            }
            auto route = node.table->FindNode(destination);
            char line[96];
            if (!route.has_value()) {
                std::snprintf(line, sizeof(line), "0x%04X: no entry\n",
                              address);
            } else {
                std::snprintf(line, sizeof(line),
                              "0x%04X: via 0x%04X hops=%d active=%d\n", address,
                              route->next_hop, route->routing_entry.hop_count,
                              route->is_active ? 1 : 0);
            }
            out += line;
        }
        return out;
    }

   private:
    struct Node {
        std::unique_ptr<DistanceVectorRoutingTable> table;
        bool alive = true;
        uint32_t next_cleanup_ms = 0;
    };

    void RunSuperframe() {
        for (auto& [address, node] : nodes_) {
            if (!node.alive) {
                continue;
            }
            node.table->UpdateLinkStatistics();
            if (now_ms_ >= node.next_cleanup_ms) {
                node.next_cleanup_ms = now_ms_ + kCleanupIntervalMs;
                node.table->RemoveInactiveNodes(now_ms_, kRouteTimeoutMs,
                                                kNodeTimeoutMs);
            }
        }

        uint32_t slot = 0;
        for (auto& [sender_address, sender] : nodes_) {
            ++slot;
            if (!sender.alive) {
                continue;
            }
            auto entries = sender.table->GetNextBroadcastSlice(sender_address,
                                                               kSliceCapacity);
            sender.table->NotifyLocalRoutingBroadcast();

            for (auto& [receiver_address, receiver] : nodes_) {
                if (receiver_address == sender_address || !receiver.alive ||
                    !hears_(sender_address, receiver_address, frame_)) {
                    continue;
                }
                uint8_t reception_quality = 0;
                for (const auto& entry : entries) {
                    if (entry.destination == receiver_address) {
                        reception_quality = entry.reception_quality;
                    }
                }
                receiver.table->ProcessRoutingTableMessage(
                    sender_address, entries, now_ms_ + slot * kSlotMs,
                    reception_quality, kMaxHops);
            }
        }

        now_ms_ += kSuperframeMs;
        ++frame_;
    }

    std::map<AddressType, Node> nodes_;
    Hears hears_;
    uint32_t now_ms_ = 1'000'000;
    size_t frame_ = 0;
};

constexpr AddressType kA = 0x0001;
constexpr AddressType kB = 0x0002;
constexpr AddressType kC = 0x0003;
constexpr AddressType kD = 0x0004;

/// Superframes in the 20 minutes allowed for a withdrawal to complete
constexpr size_t kWithdrawalFrames = 120;
/// Superframes in the 40 minutes allowed for a loop to count up to max_hops
constexpr size_t kLoopWithdrawalFrames = 240;
/// Superframes in the 20 minutes watched after the withdrawal
constexpr size_t kWatchedFrames = 120;

bool Linked(AddressType a, AddressType b, AddressType x, AddressType y) {
    return (a == x && b == y) || (a == y && b == x);
}

/// D hangs off A. B and C are neighbours of A and of each other.
bool SharedNextHopLinks(AddressType from, AddressType to, size_t /*frame*/) {
    return Linked(from, to, kD, kA) || Linked(from, to, kA, kB) ||
           Linked(from, to, kA, kC) || Linked(from, to, kB, kC);
}

/// D hangs off A. A, B and C form a triangle whose A-C side delivers every
/// second superframe.
bool LossyTriangleLinks(AddressType from, AddressType to, size_t frame) {
    if (Linked(from, to, kA, kC)) {
        return frame % 2 == 0;
    }
    return Linked(from, to, kD, kA) || Linked(from, to, kA, kB) ||
           Linked(from, to, kB, kC);
}

constexpr AddressType kE = 0x0005;

/// A value in 0..99 that depends on the frame and the link only
uint32_t Chance(AddressType from, AddressType to, size_t frame) {
    uint32_t x = static_cast<uint32_t>(frame) * 2654435761u ^
                 (static_cast<uint32_t>(from) << 16 | to) * 40503u;
    x ^= x >> 13;
    x *= 2246822519u;
    x ^= x >> 16;
    return x % 100;
}

/// A, B, C and E hear each other, with one frame in twenty lost. D is in
/// range of A only, and that link loses `loss_percent` of the frames.
RoutingMesh::Hears WeaklyHeardLinks(uint32_t loss_percent) {
    return [loss_percent](AddressType from, AddressType to, size_t frame) {
        if (from == kD || to == kD) {
            return Linked(from, to, kD, kA) &&
                   Chance(from, to, frame) >= loss_percent;
        }
        return Chance(from, to, frame) >= 5;
    };
}

RoutingTableEntry MakeEntry(AddressType destination, uint8_t hop_count,
                            AddressType next_hop) {
    RoutingTableEntry entry;
    entry.destination = destination;
    entry.hop_count = hop_count;
    entry.link_quality = 200;
    entry.next_hop = next_hop;
    return entry;
}

}  // namespace

/**
 * @brief Fixture for one table fed with hand-built routing messages
 *
 * The table holds a settled 2-hop route to kRemote through kNextHop, last
 * advertised at `last_advertised_`.
 */
class RoutingTableWithdrawalUnitTest : public ::testing::Test {
   protected:
    static constexpr AddressType kLocal = 0x1000;
    static constexpr AddressType kNextHop = 0x1001;
    static constexpr AddressType kOther = 0x1002;
    static constexpr AddressType kRemote = 0x2000;
    static constexpr uint8_t kQuality = 200;
    static constexpr uint8_t kMaxHops = 10;
    static constexpr uint32_t kRoundMs = 10'000;
    static constexpr uint32_t kRouteTimeoutMs = 180'000;
    static constexpr uint32_t kNodeTimeoutMs = 300'000;

    void SetUp() override {
        table_.SetMaxHops(kMaxHops);
        for (int round = 0; round < 10; ++round) {
            now_ += kRoundMs;
            Receive(kNextHop, {MakeEntry(kRemote, 1, kRemote)});
            Receive(kOther, {});
        }
        last_advertised_ = now_;
        ASSERT_EQ(table_.FindNextHop(kRemote), kNextHop);
    }

    bool Receive(AddressType source,
                 const std::vector<RoutingTableEntry>& entries) {
        return table_.ProcessRoutingTableMessage(source, entries, now_,
                                                 kQuality, kMaxHops);
    }

    /// One round in which the next hop is heard but is silent about kRemote
    /// and the other neighbour sends `from_other`
    void RoundWithoutAdvertisement(
        const std::vector<RoutingTableEntry>& from_other) {
        now_ += kRoundMs;
        Receive(kNextHop, {});
        Receive(kOther, from_other);
    }

    NetworkNodeRoute RemoteRoute() {
        auto route = table_.FindNode(kRemote);
        EXPECT_TRUE(route.has_value());
        return route.value_or(NetworkNodeRoute{});
    }

    DistanceVectorRoutingTable table_{kLocal};
    uint32_t now_ = 1'000'000;
    uint32_t last_advertised_ = 0;
};

/**
 * @brief Two neighbours that share a next hop drop a node that left
 *
 * B and C both reach D through A. D is switched off and A stops advertising
 * it, so B and C must let their routes to D expire.
 */
TEST(RoutingTableWithdrawalTest, SharedNextHopRouteExpiresAfterNodeLeaves) {
    RoutingMesh mesh;
    for (AddressType address : {kA, kB, kC, kD}) {
        mesh.AddNode(address);
    }
    mesh.SetHears(SharedNextHopLinks);

    mesh.RunSuperframes(20);
    ASSERT_EQ(mesh.Table(kB).FindNextHop(kD), kA) << mesh.Describe(kD);
    ASSERT_EQ(mesh.Table(kC).FindNextHop(kD), kA) << mesh.Describe(kD);

    mesh.SwitchOff(kD);
    mesh.RunSuperframes(kWithdrawalFrames);

    EXPECT_EQ(mesh.CountSuperframesWithRouteTo(kD, kWatchedFrames), 0u)
        << mesh.Describe(kD);
    EXPECT_FALSE(mesh.AnyEntryFor(kD)) << mesh.Describe(kD);
}

/**
 * @brief A mention by a neighbour that is not the next hop keeps no route
 *        fresh
 */
TEST_F(RoutingTableWithdrawalUnitTest,
       MentionByOtherNeighbourDoesNotRefreshRoute) {
    // The other neighbour repeats the route it holds through the same next
    // hop, one hop longer than the stored one.
    const std::vector<RoutingTableEntry> mention{
        MakeEntry(kRemote, 2, kNextHop)};
    while (now_ - last_advertised_ <= kRouteTimeoutMs) {
        RoundWithoutAdvertisement(mention);
    }

    auto route = RemoteRoute();
    EXPECT_EQ(route.next_hop, kNextHop);
    EXPECT_EQ(route.last_seen, last_advertised_);

    table_.RemoveInactiveNodes(now_, kRouteTimeoutMs, kNodeTimeoutMs);
    EXPECT_EQ(table_.FindNextHop(kRemote), 0);
}

/**
 * @brief An advertisement by the next hop keeps the route fresh
 */
TEST_F(RoutingTableWithdrawalUnitTest, AdvertisementByNextHopRefreshesRoute) {
    while (now_ - last_advertised_ <= kRouteTimeoutMs) {
        now_ += kRoundMs;
        Receive(kNextHop, {MakeEntry(kRemote, 1, kRemote)});
    }

    EXPECT_EQ(RemoteRoute().last_seen, now_);
    table_.RemoveInactiveNodes(now_, kRouteTimeoutMs, kNodeTimeoutMs);
    EXPECT_EQ(table_.FindNextHop(kRemote), kNextHop);
}

/**
 * @brief Mentions by another neighbour do not keep an expired route from
 *        being removed
 */
TEST_F(RoutingTableWithdrawalUnitTest,
       MentionByOtherNeighbourDoesNotRefreshInactiveRoute) {
    while (now_ - last_advertised_ <= kRouteTimeoutMs) {
        RoundWithoutAdvertisement({});
    }
    table_.RemoveInactiveNodes(now_, kRouteTimeoutMs, kNodeTimeoutMs);
    ASSERT_FALSE(RemoteRoute().is_active);

    const std::vector<RoutingTableEntry> mention{
        MakeEntry(kRemote, 2, kNextHop)};
    while (now_ - last_advertised_ <= kNodeTimeoutMs) {
        RoundWithoutAdvertisement(mention);
    }
    EXPECT_EQ(RemoteRoute().last_seen, last_advertised_);

    table_.RemoveInactiveNodes(now_, kRouteTimeoutMs, kNodeTimeoutMs);
    EXPECT_FALSE(table_.IsNodePresent(kRemote));
}

/**
 * @brief The shared next hop topology with the cleanup timers of B and C
 *        half an interval apart
 */
TEST(RoutingTableWithdrawalTest,
     SharedNextHopRouteExpiresWithStaggeredCleanup) {
    RoutingMesh mesh;
    mesh.AddNode(kA);
    mesh.AddNode(kB);
    mesh.AddNode(kC, RoutingMesh::kCleanupIntervalMs / 2);
    mesh.AddNode(kD);
    mesh.SetHears(SharedNextHopLinks);

    mesh.RunSuperframes(20);
    ASSERT_EQ(mesh.Table(kB).FindNextHop(kD), kA) << mesh.Describe(kD);
    ASSERT_EQ(mesh.Table(kC).FindNextHop(kD), kA) << mesh.Describe(kD);

    mesh.SwitchOff(kD);
    mesh.RunSuperframes(kLoopWithdrawalFrames);

    EXPECT_EQ(mesh.CountSuperframesWithRouteTo(kD, kWatchedFrames), 0u)
        << mesh.Describe(kD);
    EXPECT_TRUE(mesh.Walk(kA, kD, 6).empty()) << mesh.Describe(kD);
    EXPECT_FALSE(mesh.AnyEntryFor(kD)) << mesh.Describe(kD);
}

/**
 * @brief A triangle with one lossy side keeps no loop towards a node that
 *        left
 *
 * C hears A every second superframe only. Its route through A expires and,
 * after the hold time, it takes the path through B, one hop longer.
 */
TEST(RoutingTableWithdrawalTest, LossyTriangleKeepsNoLoopAfterNodeLeaves) {
    RoutingMesh mesh;
    for (AddressType address : {kA, kB, kC, kD}) {
        mesh.AddNode(address);
    }
    mesh.SetHears(LossyTriangleLinks);

    mesh.RunSuperframes(120);
    ASSERT_EQ(mesh.Table(kA).FindNextHop(kD), kD) << mesh.Describe(kD);
    ASSERT_EQ(mesh.Table(kB).FindNextHop(kD), kA) << mesh.Describe(kD);
    ASSERT_NE(mesh.Table(kC).FindNextHop(kD), 0) << mesh.Describe(kD);

    mesh.SwitchOff(kD);
    mesh.RunSuperframes(kLoopWithdrawalFrames);

    EXPECT_EQ(mesh.CountSuperframesWithRouteTo(kD, kWatchedFrames), 0u)
        << mesh.Describe(kD);
    EXPECT_TRUE(mesh.Walk(kA, kD, 6).empty()) << mesh.Describe(kD);
    EXPECT_FALSE(mesh.AnyEntryFor(kD)) << mesh.Describe(kD);
}

/**
 * @brief A longer path advertised by the next hop does not keep the stored
 *        route fresh, and does not replace it once the route has expired
 */
TEST_F(RoutingTableWithdrawalUnitTest,
       LongerPathFromNextHopIsNotTakenAfterExpiry) {
    const std::vector<RoutingTableEntry> longer{MakeEntry(kRemote, 3, kOther)};
    while (now_ - last_advertised_ <= kRouteTimeoutMs) {
        now_ += kRoundMs;
        EXPECT_FALSE(Receive(kNextHop, longer));
    }

    auto route = RemoteRoute();
    EXPECT_TRUE(route.is_active);
    EXPECT_EQ(route.routing_entry.hop_count, 2);
    EXPECT_EQ(route.last_seen, last_advertised_);

    table_.RemoveInactiveNodes(now_, kRouteTimeoutMs, kNodeTimeoutMs);
    ASSERT_EQ(table_.FindNextHop(kRemote), 0);

    for (int round = 0; round < 4; ++round) {
        now_ += kRoundMs;
        EXPECT_FALSE(Receive(kNextHop, longer));
    }

    route = RemoteRoute();
    EXPECT_FALSE(route.is_active);
    EXPECT_EQ(route.next_hop, kNextHop);
    EXPECT_EQ(route.routing_entry.hop_count, 2);
    EXPECT_EQ(route.last_seen, last_advertised_);
}

/**
 * @brief A longer path advertised by another neighbour changes nothing
 */
TEST_F(RoutingTableWithdrawalUnitTest, LongerPathFromOtherNeighbourIsIgnored) {
    now_ += kRoundMs;
    Receive(kOther, {MakeEntry(kRemote, 3, 0x3000)});

    auto route = RemoteRoute();
    EXPECT_TRUE(route.is_active);
    EXPECT_EQ(route.next_hop, kNextHop);
    EXPECT_EQ(route.routing_entry.hop_count, 2);
}

/**
 * @brief A path beyond max_hops advertised by the next hop does not keep the
 *        stored route fresh
 */
TEST_F(RoutingTableWithdrawalUnitTest,
       PathBeyondMaxHopsFromNextHopDoesNotRefreshRoute) {
    const std::vector<RoutingTableEntry> too_long{
        MakeEntry(kRemote, kMaxHops, kOther)};
    while (now_ - last_advertised_ <= kRouteTimeoutMs) {
        now_ += kRoundMs;
        Receive(kNextHop, too_long);
    }
    EXPECT_EQ(RemoteRoute().last_seen, last_advertised_);

    table_.RemoveInactiveNodes(now_, kRouteTimeoutMs, kNodeTimeoutMs);
    EXPECT_EQ(table_.FindNextHop(kRemote), 0);

    // The next hop itself stays a usable neighbour.
    EXPECT_EQ(table_.FindNextHop(kNextHop), kNextHop);
}

/**
 * @brief A node that only one node hears, over a link that loses most
 *        frames, is never reached through a ring
 *
 * D is in range of A only. B, C and E learn D from A, and A hears them
 * advertise it back with a path quality that is better than its own poor
 * link.
 */
class WeaklyHeardNodeTest : public ::testing::TestWithParam<uint32_t> {};

TEST_P(WeaklyHeardNodeTest, NextHopsNeverFormARing) {
    RoutingMesh mesh;
    for (AddressType address : {kA, kB, kC, kD, kE}) {
        mesh.AddNode(address);
    }
    mesh.SetHears(WeaklyHeardLinks(GetParam()));

    size_t with_ring = 0;
    int highest_hop_count = 0;
    std::string first_ring;
    for (size_t frame = 0; frame < 600; ++frame) {
        mesh.RunSuperframes(1);
        if (mesh.HasRing(kD)) {
            ++with_ring;
            if (first_ring.empty()) {
                first_ring = "superframe " + std::to_string(frame) + "\n" +
                             mesh.Describe(kD);
            }
        }
        highest_hop_count =
            std::max(highest_hop_count, mesh.HighestHopCount(kD));
    }
    std::printf(
        "[UNITRING] loss=%u superframes_with_ring=%zu "
        "highest_hop_count=%d\n",
        GetParam(), with_ring, highest_hop_count);

    EXPECT_EQ(with_ring, 0u) << first_ring;
    // D is one hop from A, and a node can learn it through up to three
    // others
    EXPECT_LE(highest_hop_count, 4);
}

INSTANTIATE_TEST_SUITE_P(Loss, WeaklyHeardNodeTest,
                         ::testing::Values(50u, 70u, 80u, 90u));

}  // namespace test
}  // namespace loramesher
